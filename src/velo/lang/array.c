/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file array.c
 * @brief domain.velo `Array[T]` storage blocks + per-run pool (see array.h).
 */

#include "velo/lang/array.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/dtype.h"
#include "velo/lang/fp_contract.h" /* sums round each product: no FMA */
#include "velo/lang/list.h"        /* top_k's List[int] */
#include "velo/lang/tensorkern.h" /* the ONE compute core, shared with the emitted C */
#include "velo/lang/tensorkern_nn.h" /* the neural-network kernels */
#include "velo/lang/trap.h" /* the numerical guard on the float store arm */
#include "velo/lang/value.h"
#include "velo/memory_budget.h" /* the compile-time budget's wrappers */
#include "velo/memstats.h"
#include "velo/secure_zero.h"

/* Append @p a to @p pool, or free it and answer NULL if the pool cannot grow.
 * ONE place an object joins the pool, so the base and the three view
 * constructors cannot disagree about ownership. */
static struct velo_lang_array *
pool_adopt(velo_lang_array_pool_t *pool, struct velo_lang_array *a)
{
    if (a == NULL) {
        return NULL;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        struct velo_lang_array **grown =
            (struct velo_lang_array **)velo_memory_budget_realloc(
                (void *)pool->items, newcap * sizeof(struct velo_lang_array *));
        if (grown == NULL) {
            velo_memory_budget_free(a->block);
            velo_memory_budget_free(a);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    a->owner = pool; /* the shared obj-header prefix */
    pool->items[pool->count++] = a;
    return a;
}

/* A VIEW object over @p base: the same block, borrowed, with @c block NULL so
 * the pool frees it exactly once (through the base). Shape, strides and offset
 * are the caller's to fill; count is derived from the shape it sets. */
static struct velo_lang_array *
view_of(velo_lang_array_pool_t *pool, const struct velo_lang_array *base)
{
    struct velo_lang_array *v = velo_memory_budget_calloc(1, sizeof(*v));
    if (v == NULL) {
        return NULL;
    }
    v->data = base->data;
    v->block = NULL; /* borrowed — see array.h */
    v->dtype = base->dtype;
    v->sensitive = base->sensitive;
    v->move_only = base->move_only;
    return pool_adopt(pool, v);
}

struct velo_lang_array *
velo_lang_array_new(velo_lang_array_pool_t *pool, velo_dtype_t d,
                    const int64_t *shape, uint8_t ndim)
{
    int64_t count = velo_tensor_elems(shape, ndim);
    size_t bytes = velo_array_bytes(d, count);
    if (bytes == 0) {
        return NULL; /* an invalid dtype, or a shape outside the bounds */
    }
    struct velo_lang_array *a = velo_memory_budget_calloc(1, sizeof(*a));
    /* Over-allocate by the alignment and carve the aligned base out of it.
     * C11's aligned_alloc is not in MSVC's runtime, and its POSIX cousins
     * differ again — this is the one spelling that is portable to every
     * compiler this project builds under, at the cost of one extra pointer
     * per array (array.h's `block`). */
    unsigned char *raw =
        bytes <= SIZE_MAX - VELO_ARRAY_ALIGN
            ? velo_memory_budget_calloc(1, bytes + VELO_ARRAY_ALIGN)
            : NULL;
    if (a == NULL || raw == NULL) {
        velo_memory_budget_free(a);
        velo_memory_budget_free(raw);
        return NULL;
    }
    /* Compute the padding from the ADDRESS, never from an offset: malloc's
     * base is only as aligned as malloc made it (velo_arena_alloc_aligned
     * carries the same warning for the same reason). */
    size_t pad = (size_t)(-(uintptr_t)raw) & (size_t)(VELO_ARRAY_ALIGN - 1u);
    a->block = raw;
    a->data = raw + pad;
    a->count = (size_t)count;
    a->dtype = d;
    a->ndim = ndim;
    a->offset = 0;
    for (uint8_t i = 0; i < ndim; i++) {
        a->shape[i] = shape[i];
    }
    velo_tensor_row_major_strides(a->shape, ndim, a->strides);
    return pool_adopt(pool, a);
}

struct velo_lang_array *
velo_lang_array_new_sensitive(velo_lang_array_pool_t *pool, velo_dtype_t d,
                              const int64_t *shape, uint8_t ndim)
{
    struct velo_lang_array *a = velo_lang_array_new(pool, d, shape, ndim);
    if (a != NULL) {
        a->sensitive = true;
    }
    return a;
}

void
velo_lang_array_mark_move_only(struct velo_lang_array *a)
{
    a->move_only = true;
}

struct velo_lang_array *
velo_lang_array_copy(velo_lang_array_pool_t *pool,
                     const struct velo_lang_array *src)
{
    if (src == NULL) {
        return NULL;
    }
    /* A fresh COMPACT base of the source's shape, then the ONE materialization
     * rule fills it (velo_tensor_pack, dtype.h) — the same call the emitted
     * C's velo_cgarray_copy makes, which is what keeps a crossed tensor's
     * contents identical on the two backends. A VIEW is materialized here for
     * the reason it is there: it borrows a block owned by the pool that is
     * about to die. */
    struct velo_lang_array *a =
        src->sensitive
            ? velo_lang_array_new_sensitive(pool, src->dtype, src->shape,
                                            src->ndim)
            : velo_lang_array_new(pool, src->dtype, src->shape, src->ndim);
    if (a == NULL) {
        return NULL;
    }
    /* The block-alignment contract, asserted at the mint — see
     * velo_array_block_aligned (dtype.h) for why the accel arm's own guard is
     * not a substitute for it. */
    assert(velo_array_block_aligned(a->data) &&
           "a crossed storage block must keep VELO_ARRAY_ALIGN");
    if (!velo_tensor_pack(a->data, src->data, src->dtype, src->shape,
                          src->strides, src->offset, src->ndim)) {
        /* The copy is left ZERO-FILLED rather than half-written:
         * velo_lang_array_new zeroes, and pack copies nothing when it refuses.
         * It cannot refuse for a live source (its shape built the destination,
         * so every bound agrees), so this is the total posture dtype.h's
         * helpers keep, not a reachable path. The object stays pool-owned
         * either way — freeing it here would be a double free at teardown. */
        return NULL;
    }
    if (src->move_only) {
        /* A move: the source is dead from here (its owner faults). A
         * move-only array is minted compact and never viewed. */
        struct velo_lang_array *from = (struct velo_lang_array *)src;
        velo_secure_zero(from->data + (size_t)from->offset *
                                          velo_array_bytes(from->dtype, 1),
                         velo_array_bytes(from->dtype, (int64_t)from->count));
        a->move_only = true;
    }
    return a;
}

/* The value's magnitude as a double — the ONE coercion on the store path.
 * @p vk is the value's STATIC kind as pushed (the payload field
 * is chosen by it, never by the runtime tag). An int whose widening the
 * checker did not record and a bool both arrive here legitimately; the
 * checker refuses every other kind, and the int arm is the total answer. */
static double
value_as_double(velo_lang_value_t v, velo_lang_type_kind_t vk)
{
    switch (vk) {
    case VELO_LT_FLOAT:
        return v.as.f;
    case VELO_LT_BOOL:
        return v.as.b ? 1.0 : 0.0;
    default:
        return (double)v.as.i;
    }
}

/* The value as an int64 — the integer-class twin of value_as_double. A float
 * cannot reach here (the checker types `a[i]` of an integer Array as `int`,
 * and `assignable` does not widen float to int), so this needs no truncation
 * rule to answer for. */
static int64_t
value_as_int(velo_lang_value_t v, velo_lang_type_kind_t vk)
{
    return vk == VELO_LT_BOOL ? (v.as.b ? 1 : 0) : v.as.i;
}

/* Resolve @p idx against @p a's shape/strides/offset — the ONE index rule
 * (velo_tensor_offset, which the emitted C calls too), plus the rank test the
 * checker has already made a compile error. */
static bool
elem_offset(const struct velo_lang_array *a, const int64_t *idx, uint8_t n,
            int64_t *out)
{
    if (n != a->ndim) {
        return false;
    }
    return velo_tensor_offset(a->shape, a->strides, a->ndim, a->offset, idx,
                              out);
}

bool
velo_lang_array_get(const struct velo_lang_array *a, const int64_t *idx,
                    uint8_t n, velo_lang_value_t *out)
{
    int64_t off = 0;
    if (!elem_offset(a, idx, n, &off)) {
        return false;
    }
    /* THE class selection. One switch, one site — see array.h property (2). */
    switch (velo_dtype_class(a->dtype)) {
    case VELO_DTYPE_CLASS_FLOAT:
        *out = velo_lang_float(
            velo_dtype_load_f64(a->data, a->dtype, (size_t)off));
        return true;
    case VELO_DTYPE_CLASS_INT:
        *out =
            velo_lang_int(velo_dtype_load_i64(a->data, a->dtype, (size_t)off));
        return true;
    case VELO_DTYPE_CLASS_NONE:
    default:
        /* Unreachable: velo_lang_array_new refuses a classless dtype, and
         * array_from_bracket refuses a reserved name before that, so no live
         * array carries one. Total rather than asserted, the dtype.h posture.
         *
         * NOTE FOR A FUTURE READER: all three class readers now answer
         * `int` for the same input (this arm and velo_lang_array_elem_kind,
         * the checker's array_elem_type, codegen's `_i64` family). All three
         * are unreachable and total; do not take any one of them as the
         * canonical answer for a classless dtype, because there isn't one. */
        *out = velo_lang_int(0);
        return true;
    }
}

velo_lang_type_kind_t
velo_lang_array_elem_kind(const struct velo_lang_array *a)
{
    return velo_dtype_class(a->dtype) == VELO_DTYPE_CLASS_FLOAT ? VELO_LT_FLOAT
                                                                : VELO_LT_INT;
}

velo_lang_array_store_t
velo_lang_array_set(struct velo_lang_array *a, const int64_t *idx, uint8_t n,
                    velo_lang_value_t v, velo_lang_type_kind_t vk)
{
    int64_t off = 0;
    if (!elem_offset(a, idx, n, &off)) {
        return VELO_LANG_ARRAY_STORE_RANGE;
    }
    switch (velo_dtype_class(a->dtype)) {
    case VELO_DTYPE_CLASS_FLOAT: {
        /* THE VM'S ONE NUMERICAL-GUARD SITE, and it is inside
         * the class switch on purpose: the integer arm below cannot be given
         * the same branch by mistake, because it is a different arm of the one
         * selection the whole header's property (2) is about. Disarmed, this
         * is a relaxed load and a predictable branch. */
        double d = value_as_double(v, vk);
        velo_lang_trap_t t = velo_lang_trap_check(d);
        if (t != VELO_LANG_TRAP_NONE) {
            return t == VELO_LANG_TRAP_NAN ? VELO_LANG_ARRAY_STORE_NAN
                                           : VELO_LANG_ARRAY_STORE_INF;
        }
        velo_dtype_store_f64(a->data, a->dtype, (size_t)off, d);
        break;
    }
    case VELO_DTYPE_CLASS_INT:
        velo_dtype_store_i64(a->data, a->dtype, (size_t)off,
                             value_as_int(v, vk));
        break;
    case VELO_DTYPE_CLASS_NONE:
    default:
        break;
    }
    return VELO_LANG_ARRAY_STORE_OK;
}

struct velo_lang_array *
velo_lang_array_reshape(velo_lang_array_pool_t *pool,
                        const struct velo_lang_array *a, const int64_t *shape,
                        uint8_t ndim)
{
    int64_t want = velo_tensor_elems(shape, ndim);
    if (want < 0 || (size_t)want != a->count) {
        /* STATIC WHEN BOTH COUNTS ARE, a fault when either is not
         * — so this arm is REACHABLE and the caller must tell it apart
         * from the contiguity refusal below rather than report one message for
         * both. vm.c's TENSOR_RESHAPE asks the count question itself for
         * exactly that reason. */
        return NULL;
    }
    /* CONTIGUITY IS THE ONE RUNTIME CONDITION. A reshape reinterprets a RUN of
     * elements, and a transposed view is not one — no stride vector describes
     * the result. Copying instead would make a "view" sometimes alias and
     * sometimes not, which is a worse answer than a positioned fault. */
    if (!velo_tensor_contiguous(a->shape, a->strides, a->ndim)) {
        return NULL;
    }
    struct velo_lang_array *v = view_of(pool, a);
    if (v == NULL) {
        return NULL;
    }
    v->ndim = ndim;
    v->offset = a->offset;
    v->count = (size_t)want;
    for (uint8_t i = 0; i < ndim; i++) {
        v->shape[i] = shape[i];
    }
    velo_tensor_row_major_strides(v->shape, ndim, v->strides);
    return v;
}

struct velo_lang_array *
velo_lang_array_transpose(velo_lang_array_pool_t *pool,
                          const struct velo_lang_array *a)
{
    struct velo_lang_array *v = view_of(pool, a);
    if (v == NULL) {
        return NULL;
    }
    v->ndim = a->ndim;
    v->offset = a->offset;
    v->count = a->count;
    for (uint8_t i = 0; i < a->ndim; i++) {
        v->shape[i] = a->shape[a->ndim - 1 - i];
        v->strides[i] = a->strides[a->ndim - 1 - i];
    }
    return v;
}

struct velo_lang_array *
velo_lang_array_slice(velo_lang_array_pool_t *pool,
                      const struct velo_lang_array *a, int64_t lo, int64_t hi,
                      int64_t step)
{
    /* `step <= 0` cannot happen for a compiling program (the checker folds
     * and refuses zero/negative) — checked anyway rather than
     * assumed, the same posture `velo_tensor_slice_ok` already documents for
     * `lo`/`hi`. */
    if (!velo_tensor_slice_ok(a->shape[0], lo, hi) || step <= 0) {
        return NULL; /* the checker proves this statically */
    }
    struct velo_lang_array *v = view_of(pool, a);
    if (v == NULL) {
        return NULL;
    }
    v->ndim = a->ndim;
    /* THE RANGE IS AN OFFSET, NOT A COPY: the strides are untouched by `lo`,
     * so a slice of a transposed view stays transposed and a slice of a
     * slice composes by addition. `step` DOES touch axis 0's stride —
     * multiplying it is what turns "every element" into "every step-th
     * element" without copying anything. */
    v->offset = a->offset + lo * a->strides[0];
    for (uint8_t i = 0; i < a->ndim; i++) {
        v->shape[i] = a->shape[i];
        v->strides[i] = a->strides[i];
    }
    /* Integer ceil of a positive step; step == 1 reduces to the unchanged
     * `hi - lo`. `1 + (hi - lo - 1) / step`, not `(hi - lo + step - 1) /
     * step`: `velo_tensor_slice_ok` above already guarantees `hi > lo`, so
     * `hi - lo - 1` cannot be negative, and this form never adds `step`
     * before dividing — the other form is signed-overflow UB for a step near
     * INT64_MAX (found in review; the checker now also bounds a folded step
     * to VELO_ARRAY_MAX_LEN, but this formula does not depend on that guard
     * staying in place). */
    v->shape[0] = 1 + (hi - lo - 1) / step;
    v->strides[0] = a->strides[0] * step;
    v->count = (size_t)velo_tensor_elems(v->shape, v->ndim);
    return v;
}

struct velo_lang_array *
velo_lang_array_row(velo_lang_array_pool_t *pool,
                    const struct velo_lang_array *a, const int64_t *idx,
                    uint8_t n)
{
    int64_t off = 0;
    /* ONE INDEX RULE (velo_tensor_offset, dtype.h): the negative-from-the-end
     * convention and the per-axis bound are the element accessor's, applied to
     * the LEADING `n` axes. Nothing here re-derives either, so `x[i][j]` and
     * `x[i, j]` cannot disagree about what is in range. */
    if (n == 0 || n >= a->ndim ||
        !velo_tensor_offset(a->shape, a->strides, n, a->offset, idx, &off)) {
        return NULL;
    }
    struct velo_lang_array *v = view_of(pool, a);
    if (v == NULL) {
        return NULL;
    }
    v->ndim = (uint8_t)(a->ndim - n);
    v->offset = off;
    /* THE REMAINING AXES ARE INHERITED VERBATIM, shape and stride together —
     * so a row of a row-major base is contiguous (and fuses, and reaches the
     * accel kernel's leading-dimension form) while a row of a transposed view
     * stays strided and simply takes the pure core's path. */
    for (uint8_t i = 0; i < v->ndim; i++) {
        v->shape[i] = a->shape[n + i];
        v->strides[i] = a->strides[n + i];
    }
    v->count = (size_t)velo_tensor_elems(v->shape, v->ndim);
    return v;
}

void
velo_lang_array_pool_rewind(velo_lang_array_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_ARRAY, pool->count, pool->cap);
    for (size_t i = mark; i < pool->count; i++) {
        const struct velo_lang_array *a = pool->items[i];
        if (a->sensitive && a->block != NULL) {
            velo_secure_zero(a->data,
                             velo_array_bytes(a->dtype, (int64_t)a->count));
        }
        /* `block`, not `data`: the aligned base is an interior pointer. */
        velo_memory_budget_free(pool->items[i]->block);
        velo_memory_budget_free(pool->items[i]);
    }
    if (mark < pool->count) {
        pool->count = mark;
    }
}

void
velo_lang_array_pool_free(velo_lang_array_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_lang_array_pool_rewind(pool, 0);
    velo_memory_budget_free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}

/* ------------------------------------------------------------------------ */
/* THE COMPUTE KERNELS — the VM's half.                       */
/*                                                                           */
/* Nothing here computes: each wrapper builds the borrowed ref the shared     */
/* core takes, allocates the result in the run's pool, and hands back the     */
/* core's verdict. `velo_cgtensor_*` in cgarray.h is the same three steps     */
/* against the arena, and both call tensorkern.h — which is the whole point   */
/* of the shared shape, since a kernel that existed twice could answer twice. */
/* ------------------------------------------------------------------------ */

/* A borrowed description of @p a for the shared core. */
static velo_tensor_ref_t
array_ref(const struct velo_lang_array *a)
{
    velo_tensor_ref_t r;
    r.data = a->data;
    r.shape = a->shape;
    r.strides = a->strides;
    r.off = a->offset;
    r.dtype = a->dtype;
    r.ndim = a->ndim;
    return r;
}

/* A zero-filled result of @p a's own dtype and shape. */
static struct velo_lang_array *
array_like(velo_lang_array_pool_t *pool, const struct velo_lang_array *a)
{
    return velo_lang_array_new(pool, a->dtype, a->shape, a->ndim);
}

struct velo_lang_array *
velo_lang_array_binop(velo_lang_array_pool_t *pool, int op,
                      const struct velo_lang_array *a,
                      const struct velo_lang_array *b, velo_tensor_kern_t *st)
{
    /* THE RESULT SHAPE IS THE BROADCAST (numpy's rule), not the
     * left operand's: `row + a` and `a + row` must mint the same block, and a
     * stretched operand's own extent is 1 on the axis the result is widest on.
     * `velo_tensor_bcast_shape` is the ONE spelling of that shape — cgarray.h's
     * `velo_cgtensor_binop` calls the same one, so the two backends cannot
     * allocate differently. A pair with no broadcast shape is refused HERE
     * rather than by the kernel, because there is no shape to allocate the
     * result with; the block minted for the refusal is never read (every caller
     * reports `*st` first). */
    int64_t shape[VELO_TENSOR_MAX_RANK];
    uint8_t ndim = 0;
    bool shaped = velo_tensor_bcast_shape(shape, &ndim, a->shape, a->ndim,
                                          b->shape, b->ndim);
    struct velo_lang_array *out =
        shaped ? velo_lang_array_new(pool, a->dtype, shape, ndim)
               : array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t rb;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    if (!shaped) {
        *st = VELO_TENSOR_KERN_SHAPE;
        return out;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    rb = array_ref(b);
    *st = velo_tensor_binop((velo_tensor_op_t)op, &ro, &ra, &rb);
    return out;
}

struct velo_lang_array *
velo_lang_array_binop_scalar(velo_lang_array_pool_t *pool, int op,
                             const struct velo_lang_array *a,
                             velo_lang_value_t sv, bool s_right,
                             velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    /* THE CLASS SELECTS THE ACCESSOR AT ONE SITE, array.h's property (2) and
     * velo_lang_array_sum's own posture: an integer-format tensor cannot read
     * its broadcast operand through the float field, and the compiler has
     * already widened an int scalar in a float chain, so the value's TAG is
     * never consulted. */
    *st = velo_dtype_class(a->dtype) == VELO_DTYPE_CLASS_FLOAT
              ? velo_tensor_binop_sf((velo_tensor_op_t)op, &ro, &ra, sv.as.f,
                                     s_right)
              : velo_tensor_binop_si((velo_tensor_op_t)op, &ro, &ra, sv.as.i,
                                     s_right);
    return out;
}

struct velo_lang_array *
velo_lang_array_relu(velo_lang_array_pool_t *pool,
                     const struct velo_lang_array *a, velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_relu(&ro, &ra);
    return out;
}

struct velo_lang_array *
velo_lang_array_abs(velo_lang_array_pool_t *pool,
                    const struct velo_lang_array *a, velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_abs(&ro, &ra);
    return out;
}

struct velo_lang_array *
velo_lang_array_unaryfn(velo_lang_array_pool_t *pool, int op,
                        const struct velo_lang_array *a, velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_unaryfn((velo_tensor_unary_op_t)op, &ro, &ra);
    return out;
}

struct velo_lang_array *
velo_lang_array_matmul(velo_lang_array_pool_t *pool,
                       const struct velo_lang_array *a,
                       const struct velo_lang_array *b, bool may_delegate,
                       velo_tensor_kern_t *st)
{
    int64_t shape[2];
    struct velo_lang_array *out;
    velo_tensor_ref_t ra;
    velo_tensor_ref_t rb;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (a->ndim != 2 || (b->ndim != 2 && b->ndim != 1)) {
        *st = VELO_TENSOR_KERN_SHAPE;
        return NULL;
    }
    shape[0] = a->shape[0];
    shape[1] = b->ndim == 2 ? b->shape[1] : 0;
    out = velo_lang_array_new(pool, a->dtype, shape, b->ndim);
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    rb = array_ref(b);
    *st = velo_tensor_matmul(&ro, &ra, &rb, may_delegate);
    return out;
}

velo_lang_value_t
velo_lang_array_sum(const struct velo_lang_array *a)
{
    velo_tensor_ref_t ra = array_ref(a);
    /* THE CLASS SELECTS THE ACCESSOR AT ONE SITE, array.h's property (2), so
     * an integer-format tensor cannot be summed through the float reduction
     * and vice versa — the pair is nowhere spelled independently. */
    if (velo_dtype_class(a->dtype) == VELO_DTYPE_CLASS_FLOAT) {
        return velo_lang_float(velo_tensor_sum_f(&ra));
    }
    return velo_lang_int(velo_tensor_sum_i(&ra));
}

velo_lang_value_t
velo_lang_array_mean(const struct velo_lang_array *a)
{
    velo_tensor_ref_t ra = array_ref(a);
    return velo_lang_float(velo_tensor_mean_f(&ra));
}

struct velo_lang_array *
velo_lang_array_reduce_axis(velo_lang_array_pool_t *pool,
                            const struct velo_lang_array *a, int64_t axis,
                            bool want_mean, velo_tensor_kern_t *st)
{
    int64_t out_shape[1];
    struct velo_lang_array *out;
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (a->ndim != 2 || (axis != 0 && axis != 1)) {
        *st = VELO_TENSOR_KERN_SHAPE;
        return NULL;
    }
    out_shape[0] = axis == 0 ? a->shape[1] : a->shape[0];
    out = velo_lang_array_new(pool, a->dtype, out_shape, 1);
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_reduce_axis(&ro, &ra, axis, want_mean);
    return out;
}

struct velo_lang_array *
velo_lang_array_softmax(velo_lang_array_pool_t *pool,
                        const struct velo_lang_array *a, int64_t axis,
                        bool causal, velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_softmax(&ro, &ra, axis, causal);
    return out;
}

struct velo_lang_array *
velo_lang_array_norm(velo_lang_array_pool_t *pool,
                     const struct velo_lang_array *a,
                     const struct velo_lang_array *g,
                     const struct velo_lang_array *b, double eps,
                     velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t rg;
    velo_tensor_ref_t rb;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    rg = array_ref(g);
    if (b != NULL) {
        rb = array_ref(b);
    }
    *st = velo_tensor_norm(&ro, &ra, &rg, b != NULL ? &rb : NULL, eps);
    return out;
}

struct velo_lang_array *
velo_lang_array_take(velo_lang_array_pool_t *pool,
                     const struct velo_lang_array *a, const int64_t *ids,
                     int64_t n, velo_tensor_kern_t *st)
{
    int64_t shape[2];
    struct velo_lang_array *out;
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (a->ndim < 1 || a->ndim > 2) {
        *st = VELO_TENSOR_KERN_SHAPE;
        return NULL;
    }
    shape[0] = n;
    shape[1] = a->ndim == 2 ? a->shape[1] : 0;
    out = velo_lang_array_new(pool, a->dtype, shape, a->ndim);
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_take(&ro, &ra, ids, n);
    return out;
}

velo_lang_value_t
velo_lang_array_max(const struct velo_lang_array *a, bool want_argmax,
                    velo_tensor_kern_t *st)
{
    velo_tensor_ref_t ra = array_ref(a);
    if (want_argmax) {
        int64_t at = 0;
        *st = velo_tensor_argmax(&ra, &at);
        return velo_lang_int(at);
    }
    if (velo_dtype_class(a->dtype) == VELO_DTYPE_CLASS_FLOAT) {
        double v = 0.0;
        *st = velo_tensor_max_f(&ra, &v);
        return velo_lang_float(v);
    }
    {
        int64_t v = 0;
        *st = velo_tensor_max_i(&ra, &v);
        return velo_lang_int(v);
    }
}

struct velo_lang_list *
velo_lang_array_top_k(struct velo_lang_list_pool *pool,
                      const struct velo_lang_array *a, int64_t k,
                      velo_tensor_kern_t *st)
{
    velo_tensor_ref_t ra = array_ref(a);
    struct velo_lang_list *out;
    *st = velo_tensor_top_k_check(&ra, k);
    if (*st != VELO_TENSOR_KERN_OK) {
        return NULL;
    }
    out = velo_lang_list_new(pool, (size_t)k, VELO_LT_INT);
    if (out == NULL) {
        return NULL;
    }
    *st = velo_tensor_top_k(&ra, k, out->body.velo__items);
    return out;
}

struct velo_lang_array *
velo_lang_array_normalize(velo_lang_array_pool_t *pool,
                          const struct velo_lang_array *a, double eps,
                          velo_tensor_kern_t *st)
{
    struct velo_lang_array *out = array_like(pool, a);
    velo_tensor_ref_t ra;
    velo_tensor_ref_t ro;
    *st = VELO_TENSOR_KERN_OK;
    if (out == NULL || out->data == NULL) {
        return NULL;
    }
    ro = array_ref(out);
    ra = array_ref(a);
    *st = velo_tensor_normalize(&ro, &ra, eps);
    return out;
}

/* ------------------------------------------------------------------------ */
/* THE FUSED-CHAIN EVALUATOR — see array.h and                               */
/* fuse.h for the full argument. The VM's twin of the C backend's automatic  */
/* elementwise fusion: one double/int64 accumulator per element, narrowed   */
/* to the storage format exactly once.                                      */
/* ------------------------------------------------------------------------ */

bool
velo_lang_array_flat(const struct velo_lang_array *a)
{
    return velo_tensor_contiguous(a->shape, a->strides, a->ndim);
}

bool
velo_lang_array_fuse_ok(const struct velo_lang_array *a,
                        const struct velo_lang_array *b)
{
    if (!velo_lang_array_flat(b) || a->ndim != b->ndim) {
        return false;
    }
    for (uint8_t i = 0; i < a->ndim; i++) {
        if (a->shape[i] != b->shape[i]) {
            return false;
        }
    }
    return true;
}

/* The float-class evaluation loop: one `double` per element, in `recipe`'s
 * own RPN order, narrowed to the storage format exactly once at the store.
 * @p dstack is CALLER-OWNED scratch (sized to `recipe->max_depth`, the exact
 * bound for THIS evaluator's fixed left-then-right order — see
 * velo_lang_array_fused_eval's own doc), so the per-element loop allocates
 * nothing. Every load and the one store read
 * `recipe->dtype`, the checker-proven format EVERY leaf and the result
 * share, rather than each leaf's own (agreeing) recorded dtype — matching
 * native's own one-compile-time-constant spelling (cgarray.h's
 * `velo_cgarray_ref` doc) instead of leaving the field merely recorded. */
static void
fused_eval_float(const velo_fuse_recipe_t *recipe,
                 const velo_tensor_ref_t *refs, const velo_tensor_ref_t *ro,
                 struct velo_lang_array *out, const velo_lang_value_t *scalars,
                 double *dstack, velo_tensor_kern_t *st)
{
    velo_dtype_t dt = (velo_dtype_t)recipe->dtype;
    int64_t n = velo_tensor_elems(ro->shape, ro->ndim);
    for (int64_t k = 0; k < n; k++) {
        uint32_t sp = 0;
        int dz = 0;
        for (uint32_t s = 0; s < recipe->nsteps; s++) {
            const velo_fuse_step_t *step = &recipe->steps[s];
            switch ((velo_fuse_step_kind_t)step->kind) {
            case VELO_FUSE_STEP_LEAF:
                dstack[sp++] = velo_dtype_load_f64(
                    refs[step->a].data, dt,
                    (size_t)velo_tensor_lin(&refs[step->a], k, true));
                break;
            case VELO_FUSE_STEP_SCALAR:
                /* THE SAME VALUE FOR EVERY ELEMENT, at FULL binary64
                 * precision — never pre-narrowed to the storage format, which
                 * would be a second rounding point the unfused kernel
                 * (velo_tensor_binop_sf) does not have either. */
                dstack[sp++] = scalars[step->a].as.f;
                break;
            case VELO_FUSE_STEP_BINOP: {
                /* sp >= 2 here BY CONSTRUCTION: `recipe` is a well-formed RPN
                 * program over a binary-tree AST (compiler.c's
                 * build_fuse_steps mirrors codegen_stmt_fuse.c's
                 * fuse_scalar_expr node for node), so a BINOP step is only ever
                 * emitted after both of its operand subtrees have already
                 * pushed their one result — never fewer than two prior pushes.
                 */
                double y = dstack[--sp];
                double x = dstack[--sp];
                /* DIVISION IS THE ONE OPERATOR THAT CAN FAIL and is dispatched
                 * around the total three exactly as the unfused kernel does —
                 * see velo_tensor_div_f, whose doc also says why checking
                 * division inside the fused loop is legal where checking the
                 * numerical guard's intermediates is not. */
                dstack[sp++] =
                    (velo_tensor_op_t)step->a == VELO_TENSOR_OP_DIV
                        ? velo_tensor_div_f(x, y, &dz)
                        : velo_tensor_scalar_f((velo_tensor_op_t)step->a, x, y);
                break;
            }
            case VELO_FUSE_STEP_RELU:
                dstack[sp - 1] = velo_tensor_relu_f(dstack[sp - 1]);
                break;
            case VELO_FUSE_STEP_ABS:
                dstack[sp - 1] = velo_tensor_abs_f(dstack[sp - 1]);
                break;
            case VELO_FUSE_STEP_UNARYFN:
                /* THE TRANSCENDENTAL KERNELS (classifier
                 * C4), float-only by construction — an integer recipe never
                 * carries this step (`exp`/`log`/`sigmoid`/`tanh` refuse an
                 * integer-dtype receiver at the type), so this arm never
                 * reaches fused_eval_int. */
                dstack[sp - 1] = velo_tensor_unary_f(
                    (velo_tensor_unary_op_t)step->a, dstack[sp - 1]);
                break;
            default:
                /* Unreachable: fuse_step_push (compiler.c) never writes a
                 * fourth kind. Refuse rather than silently treat it as
                 * RELU — the assert-first-then-decline shape park-count's
                 * own guard (CLAUDE.md) uses for the identical reason: a
                 * saved predicate here would still be an out-of-bounds
                 * `dstack[sp - 1]` at sp==0, which the assert makes loud in
                 * a debug build instead of a release-mode OOB read. */
                assert(false && "internal: unrecognised fuse step kind");
                *st = VELO_TENSOR_KERN_SHAPE;
                return;
            }
        }
        {
            double v = dstack[0];
            velo_lang_trap_t t;
            if (dz != 0) {
                *st = VELO_TENSOR_KERN_DIVZERO;
                return;
            }
            t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                *st = velo_tensor_kern_of_trap(t);
                return;
            }
            velo_dtype_store_f64(out->data, dt, (size_t)(ro->off + k), v);
        }
    }
}

/* The integer-class twin of fused_eval_float — no numerical guard (no
 * integer value is non-finite), wrapping two's-complement throughout via
 * velo_tensor_scalar_i, exactly as the unfused kernels do. */
static velo_tensor_kern_t
fused_eval_int(const velo_fuse_recipe_t *recipe, const velo_tensor_ref_t *refs,
               const velo_tensor_ref_t *ro, struct velo_lang_array *out,
               const velo_lang_value_t *scalars, int64_t *istack)
{
    velo_dtype_t dt = (velo_dtype_t)recipe->dtype;
    int64_t n = velo_tensor_elems(ro->shape, ro->ndim);
    for (int64_t k = 0; k < n; k++) {
        uint32_t sp = 0;
        for (uint32_t s = 0; s < recipe->nsteps; s++) {
            const velo_fuse_step_t *step = &recipe->steps[s];
            switch ((velo_fuse_step_kind_t)step->kind) {
            case VELO_FUSE_STEP_LEAF:
                istack[sp++] = velo_dtype_load_i64(
                    refs[step->a].data, dt,
                    (size_t)velo_tensor_lin(&refs[step->a], k, true));
                break;
            case VELO_FUSE_STEP_SCALAR:
                /* No DIV twin here: `/` on an integer-dtype tensor is a
                 * compile error, so an integer recipe never carries one. */
                istack[sp++] = scalars[step->a].as.i;
                break;
            case VELO_FUSE_STEP_BINOP: {
                int64_t y = istack[--sp];
                int64_t x = istack[--sp];
                istack[sp++] = velo_dtype_wrap_i64(
                    dt, velo_tensor_scalar_i((velo_tensor_op_t)step->a, x, y));
                break;
            }
            case VELO_FUSE_STEP_RELU:
                istack[sp - 1] = velo_tensor_relu_i(istack[sp - 1]);
                break;
            case VELO_FUSE_STEP_ABS:
                istack[sp - 1] = velo_tensor_abs_i(istack[sp - 1]);
                break;
            default:
                assert(false && "internal: unrecognised fuse step kind");
                return VELO_TENSOR_KERN_SHAPE;
            }
        }
        velo_dtype_store_i64(out->data, dt, (size_t)(ro->off + k), istack[0]);
    }
    return VELO_TENSOR_KERN_OK;
}

struct velo_lang_array *
velo_lang_array_fused_eval(velo_lang_array_pool_t *pool,
                           const velo_fuse_recipe_t *recipe,
                           struct velo_lang_array *const *leaves,
                           size_t nleaves, const velo_lang_value_t *scalars,
                           size_t nscalars, velo_tensor_kern_t *st)
{
    struct velo_lang_array *out;
    velo_tensor_ref_t refs[VELO_FUSE_MAX_LEAVES];
    velo_tensor_ref_t ro;
    void *scratch;
    /* One scratch stack, SIZED ONCE per call (not per element) to
     * `recipe->max_depth` — the EXACT bound for this evaluator's fixed
     * left-then-right order (compiler.c's `fuse_max_depth`, walking the
     * same tree `build_fuse_steps` does), not `nsteps`: a reused leaf
     * (`a + a + a + ...`) has many LEAF steps but a `max_depth` of 2, since
     * each is consumed by the very next BINOP. A FIXED-SIZE inline buffer
     * here (sized to a constant, used whenever `max_depth` stays under it)
     * was tried and reverted: clang-tidy's ArrayBound analyzer correctly
     * cannot verify, across the function boundary into
     * fused_eval_float/_int, that a *runtime* `max_depth` never exceeds a
     * *compile-time* constant — the exact invariant that RPN well-formedness
     * establishes but no type signature states. One exactly-sized
     * allocation per execution is the price of a bound the analyzer (and the
     * next reader) can actually check. */
    *st = VELO_TENSOR_KERN_OK;
    if (nleaves == 0 || nleaves != recipe->nleaves ||
        nleaves > VELO_FUSE_MAX_LEAVES || nscalars != recipe->nscalars ||
        nscalars > VELO_FUSE_MAX_LEAVES || recipe->nsteps == 0 ||
        recipe->max_depth == 0) {
        *st = VELO_TENSOR_KERN_SHAPE; /* a compiler bug, not a program error —
                                          compile_fused_bind always pushes
                                          exactly recipe->nleaves leaves and
                                          builds a non-empty, well-formed
                                          recipe. */
        return NULL;
    }
    out = array_like(pool, leaves[0]);
    if (out == NULL || out->data == NULL) {
        return NULL; /* allocation failure, matching every sibling kernel's
                        own contract above (binop/relu/matmul) */
    }
    ro = array_ref(out);
    for (size_t i = 0; i < nleaves; i++) {
        refs[i] = array_ref(leaves[i]);
    }
    if (recipe->is_float) {
        scratch = calloc(recipe->max_depth, sizeof(double));
        if (scratch == NULL) {
            return NULL; /* OOM; *st stays OK, array_like's own contract */
        }
        fused_eval_float(recipe, refs, &ro, out, scalars, scratch, st);
    } else {
        scratch = calloc(recipe->max_depth, sizeof(int64_t));
        if (scratch == NULL) {
            return NULL;
        }
        *st = fused_eval_int(recipe, refs, &ro, out, scalars, scratch);
    }
    free(scratch);
    return out;
}

/* ------------------------------------------------------------------------ */
/* ONE DESCRIPTION OF AN ARRAY — see array.h.         */
/* ------------------------------------------------------------------------ */

void
velo_lang_array_stats(const struct velo_lang_array *a,
                      velo_lang_array_stats_t *out)
{
    /* NEUTRAL FIRST, so every early return below is total. */
    velo_lang_array_stats_neutral(out);
    if (a == NULL) {
        return;
    }
    out->dtype = a->dtype;
    /* CLAMPED, like the shape copy below it, and both halves or neither: a
     * reported rank whose axes are not in `shape[]` is what would let
     * `velo_debuglang_array_dim` read past the struct. Unreachable — every
     * constructor here goes through `velo_tensor_elems`, which refuses an
     * over-rank shape — so this is a belt, and a belt fastened on one side is
     * the shape of the defect it is meant to stop. */
    out->ndim = a->ndim > VELO_TENSOR_MAX_RANK ? (uint8_t)VELO_TENSOR_MAX_RANK
                                               : a->ndim;
    for (uint8_t i = 0; i < out->ndim; i++) {
        out->shape[i] = a->shape[i];
    }
    if (a->data == NULL) {
        /* The degraded object a failed allocation yields. Its count is already
         * 0, so this is belt to the shape/dtype report above rather than a
         * live path — and it keeps the walk from indexing a NULL block should
         * that ever stop being true. */
        return;
    }

    velo_tensor_ref_t r = array_ref(a);
    /* THE COUNT COMES FROM THE SHAPE, the same `velo_tensor_elems` every
     * kernel bounds its loop by, rather than from the object's own `count`
     * field: the two agree for every array this file mints, and reporting a
     * number the walk did not use is how they would stop agreeing unnoticed. */
    int64_t n = velo_tensor_elems(a->shape, a->ndim);
    bool contig = velo_tensor_ref_contiguous(&r);
    out->count = n;
    /* THE CLASS SELECTS THE ACCESSOR AT ONE SITE, array.h's property (2). It
     * is also what makes `nan_count` zero for an integer format without a
     * second condition anywhere: the integer arm has no NaN to find, because
     * there is no encoding for one — the same axis D1's numerical guard keys
     * on, and the same reason its guard cannot be given to the int store. */
    switch (velo_dtype_class(a->dtype)) {
    case VELO_DTYPE_CLASS_FLOAT: {
        double lo = 0.0;
        double hi = 0.0;
        double acc = 0.0;
        int64_t seen = 0;
        for (int64_t k = 0; k < n; k++) {
            double v = velo_dtype_load_f64(
                r.data, r.dtype, (size_t)velo_tensor_lin(&r, k, contig));
            /* trap.h's gate-INDEPENDENT classifier, never `isnan`: the guard
             * may be armed or disarmed and this must answer the same either
             * way — a statistic is not a store. */
            if (velo_lang_trap_classify(v) == VELO_LANG_TRAP_NAN) {
                out->nan_count++;
                continue;
            }
            if (seen == 0 || v < lo) {
                lo = v;
            }
            if (seen == 0 || v > hi) {
                hi = v;
            }
            acc += v;
            seen++;
        }
        if (seen > 0) {
            out->min = lo;
            out->max = hi;
            out->mean = acc / (double)seen;
        }
        return;
    }
    case VELO_DTYPE_CLASS_INT:
        break;
    case VELO_DTYPE_CLASS_NONE:
    default:
        /* Unreachable — velo_lang_array_new refuses a classless dtype, so no
         * live array carries one — and TOTAL rather than asserted, dtype.h's
         * posture. The neutral statistics are already written, and the shape
         * and count above are still the truth about the block. Written as its
         * own arm rather than folded into the integer one, because
         * velo_lang_array_get spells the same selection the same way and
         * array.h's property (2) is the claim that there is ONE site. */
        return;
    }
    if (n > 0) {
        int64_t lo = velo_dtype_load_i64(
            r.data, r.dtype, (size_t)velo_tensor_lin(&r, 0, contig));
        int64_t hi = lo;
        /* ACCUMULATED IN A `double`, not an int64, and the reason is WRAPPING
         * rather than range: this is the mean's numerator and nothing else
         * reads it, so wrapping it the way `velo_tensor_sum_i` wraps a
         * program-visible `t.sum()` would report a mean that is not the mean.
         * The sum is exact while it stays under 2^53 and a correctly-rounded
         * approximation past it — which is reachable (an I32 block at full
         * magnitude passes it around 4.2M elements, a 2048x2048 tensor) and is
         * what a mean is anyway. The MIN and MAX above are not affected: they
         * are carried as `int64_t` and only widened at the report, where an
         * I64 magnitude over 2^53 rounds (array.h says so). */
        double acc = (double)lo;
        for (int64_t k = 1; k < n; k++) {
            int64_t v = velo_dtype_load_i64(
                r.data, r.dtype, (size_t)velo_tensor_lin(&r, k, contig));
            if (v < lo) {
                lo = v;
            }
            if (v > hi) {
                hi = v;
            }
            acc += (double)v;
        }
        out->min = (double)lo;
        out->max = (double)hi;
        out->mean = acc / (double)n;
    }
}
