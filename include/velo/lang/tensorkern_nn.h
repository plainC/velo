/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tensorkern_nn.h
 * @brief The neural-network tensor kernels: the row-wise and gathering
 *        operations a transformer's forward pass is built from.
 *
 * Both backends call these, exactly as they call tensorkern.h's: the VM
 * through array.c, the emitted C through cgarray.h. The same contract holds:
 * every element is computed in binary64 and narrowed to the storage format
 * once, at the store, which is where the numerical guard (trap.h) looks; the
 * order of every reduction is fixed and stated, so the two backends (and a
 * later device kernel written from the same source) agree bit for bit. Plain
 * C over velo_tensor_ref_t: no allocation, no host facility in the math.
 */

#ifndef VELO_LANG_TENSORKERN_NN_H
#define VELO_LANG_TENSORKERN_NN_H

#include <math.h> /* exp, sqrt, INFINITY */
#include <stdbool.h>
#include <stddef.h> /* NULL, size_t */
#include <stdint.h>

#include "velo/lang/dtype.h" /* the block layout and the element accessors */
#include "velo/lang/fp_contract.h" /* sums round each product: no FMA */
#include "velo/lang/tensorkern.h"  /* velo_tensor_ref_t, velo_tensor_kern_t */
#include "velo/lang/trap.h"        /* velo_lang_trap_check */

/**
 * @brief The LANES of a rank-1 or rank-2 @p a along @p axis: how many
 *        independent vectors a row-wise kernel walks, how long each is, and
 *        the strides between and within them.
 *
 * A rank-1 tensor is one lane along axis 0. A rank-2 tensor along axis 1 is
 * one lane per row; along axis 0, one lane per column. False for any other
 * rank or axis.
 */
static inline bool
velo_tensor_lanes(const velo_tensor_ref_t *a, int64_t axis, int64_t *nlanes,
                  int64_t *len, int64_t *lane_stride, int64_t *elem_stride)
{
    if (a->ndim == 1 && axis == 0) {
        *nlanes = 1;
        *len = a->shape[0];
        *lane_stride = 0;
        *elem_stride = a->strides[0];
        return true;
    }
    if (a->ndim != 2 || (axis != 0 && axis != 1)) {
        return false;
    }
    *nlanes = a->shape[axis == 1 ? 0 : 1];
    *len = a->shape[axis];
    *lane_stride = a->strides[axis == 1 ? 0 : 1];
    *elem_stride = a->strides[axis];
    return true;
}

/**
 * @brief `out = softmax(a, axis)`: each lane's `exp(x - max) / sum`.
 *
 * Per lane, in order: the maximum of the kept elements (a NaN never wins the
 * comparison, so it reaches the output through its own exp); `e_j =
 * exp(x_j - max)`, summed in increasing position into one binary64; each
 * kept element stored as `e_j / sum`, narrowed once. A lane holding +inf, or
 * only -inf, answers nan in every kept element, as torch's softmax does.
 *
 * @p causal (rank 2, axis 1 only) keeps, in row `i` of an `[R, C]` tensor,
 * the columns `j <= i + (C - R)`: the last row sees every column, so a
 * square score matrix is the usual lower triangle and a `[1, C]` decode step
 * sees all C. A masked element stores 0. Needs `R <= C`, so every row keeps
 * at least one column.
 */
static inline velo_tensor_kern_t
velo_tensor_softmax(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                    int64_t axis, bool causal)
{
    int64_t nlanes;
    int64_t len;
    int64_t ls;
    int64_t es;
    int64_t ols;
    int64_t oes;
    int64_t onl;
    int64_t olen;
    if (!velo_tensor_ref_agrees(out, a) ||
        velo_tensor_elems(a->shape, a->ndim) < 0 ||
        !velo_tensor_lanes(a, axis, &nlanes, &len, &ls, &es) ||
        !velo_tensor_lanes(out, axis, &onl, &olen, &ols, &oes) ||
        (causal && (a->ndim != 2 || axis != 1 || nlanes > len))) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    for (int64_t l = 0; l < nlanes; l++) {
        int64_t keep = causal ? l + (len - nlanes) + 1 : len;
        int64_t base = a->off + l * ls;
        int64_t obase = out->off + l * ols;
        double m = -INFINITY;
        double sum = 0.0;
        for (int64_t j = 0; j < keep; j++) {
            double x =
                velo_dtype_load_f64(a->data, a->dtype, (size_t)(base + j * es));
            if (x > m) {
                m = x;
            }
        }
        for (int64_t j = 0; j < keep; j++) {
            sum += exp(velo_dtype_load_f64(a->data, a->dtype,
                                           (size_t)(base + j * es)) -
                       m);
        }
        for (int64_t j = 0; j < len; j++) {
            double v = 0.0;
            velo_lang_trap_t t;
            if (j < keep) {
                v = exp(velo_dtype_load_f64(a->data, a->dtype,
                                            (size_t)(base + j * es)) -
                        m) /
                    sum;
            }
            t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype,
                                 (size_t)(obase + j * oes), v);
        }
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief `out = layer_norm(a, g, b, eps)` along the LAST axis of a rank-1 or
 *        rank-2 @p a; @p b NULL is `rms_norm(a, g, eps)`.
 *
 * Per lane (a row, or the whole rank-1 vector) of length d, in order:
 * layer_norm: mean = sum(x) / d; var = sum((x - mean)^2) / d (the biased
 * variance torch uses); each element (x - mean) * (1 / sqrt(var + eps)) * g
 * + b. rms_norm: ms = sum(x^2) / d; each element x * (1 / sqrt(ms + eps)) *
 * g. Every sum is one binary64 in increasing position; each element is
 * rounded once at the store. @p g and @p b are rank 1 of extent d and the
 * receiver's dtype. An empty lane writes nothing.
 */
static inline velo_tensor_kern_t
velo_tensor_norm(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                 const velo_tensor_ref_t *g, const velo_tensor_ref_t *b,
                 double eps)
{
    int64_t axis = a->ndim - 1;
    int64_t nlanes;
    int64_t len;
    int64_t ls;
    int64_t es;
    int64_t onl;
    int64_t olen;
    int64_t ols;
    int64_t oes;
    if (!velo_tensor_ref_agrees(out, a) ||
        velo_tensor_elems(a->shape, a->ndim) < 0 ||
        !velo_tensor_lanes(a, axis, &nlanes, &len, &ls, &es) ||
        !velo_tensor_lanes(out, axis, &onl, &olen, &ols, &oes) ||
        g->ndim != 1 || g->dtype != a->dtype || g->shape[0] != len ||
        (b != NULL &&
         (b->ndim != 1 || b->dtype != a->dtype || b->shape[0] != len))) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    for (int64_t l = 0; l < nlanes; l++) {
        int64_t base = a->off + l * ls;
        int64_t obase = out->off + l * ols;
        double mean = 0.0;
        double acc = 0.0;
        double inv;
        if (len == 0) {
            continue;
        }
        if (b != NULL) {
            for (int64_t j = 0; j < len; j++) {
                mean += velo_dtype_load_f64(a->data, a->dtype,
                                            (size_t)(base + j * es));
            }
            mean /= (double)len;
        }
        for (int64_t j = 0; j < len; j++) {
            double d = velo_dtype_load_f64(a->data, a->dtype,
                                           (size_t)(base + j * es)) -
                       mean;
            acc += d * d;
        }
        inv = 1.0 / sqrt(acc / (double)len + eps);
        for (int64_t j = 0; j < len; j++) {
            double x =
                velo_dtype_load_f64(a->data, a->dtype, (size_t)(base + j * es));
            double v =
                (x - mean) * inv *
                velo_dtype_load_f64(g->data, g->dtype,
                                    (size_t)(g->off + j * g->strides[0]));
            velo_lang_trap_t t;
            if (b != NULL) {
                v += velo_dtype_load_f64(b->data, b->dtype,
                                         (size_t)(b->off + j * b->strides[0]));
            }
            t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype,
                                 (size_t)(obase + j * oes), v);
        }
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief `out = a.take(ids)`: the elements (rank 1) or rows (rank 2) of @p a
 *        at @p ids, in order — the embedding lookup.
 *
 * @p out has @p n positions along axis 0 and @p a's other extents. An id
 * counts from the end when negative, as an element read does; one outside
 * `[-len, len)` is VELO_TENSOR_KERN_INDEX, and nothing past it is written.
 * Each element is copied byte for byte in its format, so every value, a
 * NaN's payload included, comes out as it went in.
 */
static inline velo_tensor_kern_t
velo_tensor_take(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                 const int64_t *ids, int64_t n)
{
    int64_t rows;
    int64_t d;
    size_t w;
    if (a->ndim < 1 || a->ndim > 2 || out->ndim != a->ndim ||
        out->dtype != a->dtype || out->shape[0] != n ||
        (a->ndim == 2 && out->shape[1] != a->shape[1]) ||
        velo_tensor_elems(a->shape, a->ndim) < 0 ||
        velo_tensor_elems(out->shape, out->ndim) < 0) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    rows = a->shape[0];
    d = a->ndim == 2 ? a->shape[1] : 1;
    w = velo_dtype_size(a->dtype);
    for (int64_t i = 0; i < n; i++) {
        int64_t r = ids[i] < 0 ? ids[i] + rows : ids[i];
        int64_t src;
        int64_t dst;
        if (r < 0 || r >= rows) {
            return VELO_TENSOR_KERN_INDEX;
        }
        src = a->off + r * a->strides[0];
        dst = out->off + i * out->strides[0];
        for (int64_t j = 0; j < d; j++) {
            int64_t s = a->ndim == 2 ? src + j * a->strides[1] : src;
            int64_t o = out->ndim == 2 ? dst + j * out->strides[1] : dst;
            const unsigned char *from = a->data + (size_t)s * w;
            unsigned char *to = out->data + (size_t)o * w;
            for (size_t b = 0; b < w; b++) {
                to[b] = from[b];
            }
        }
    }
    return VELO_TENSOR_KERN_OK;
}

/* Does element @p i (value @p vi) rank before element @p j (value @p vj) in
 * max/argmax/top_k's order: the larger first, a NaN above every number (as
 * torch ranks one), and between equals (two NaNs included) the lower
 * position first. */
static inline bool
velo_tensor_rank_before_f(double vi, int64_t i, double vj, int64_t j)
{
    bool ni = vi != vi;
    bool nj = vj != vj;
    if (ni || nj) {
        return ni && (!nj || i < j);
    }
    if (vi != vj) {
        return vi > vj;
    }
    return i < j;
}

/* The integer twin: exact over every int64. */
static inline bool
velo_tensor_rank_before_i(int64_t vi, int64_t i, int64_t vj, int64_t j)
{
    if (vi != vj) {
        return vi > vj;
    }
    return i < j;
}

/* Does position @p i of @p a rank before position @p j (row-major positions;
 * @p contig is velo_tensor_ref_contiguous(a)). */
static inline bool
velo_tensor_rank_before(const velo_tensor_ref_t *a, bool contig, int64_t i,
                        int64_t j)
{
    size_t pi = (size_t)velo_tensor_lin(a, i, contig);
    size_t pj = (size_t)velo_tensor_lin(a, j, contig);
    if (velo_dtype_class(a->dtype) == VELO_DTYPE_CLASS_FLOAT) {
        return velo_tensor_rank_before_f(
            velo_dtype_load_f64(a->data, a->dtype, pi), i,
            velo_dtype_load_f64(a->data, a->dtype, pj), j);
    }
    return velo_tensor_rank_before_i(
        velo_dtype_load_i64(a->data, a->dtype, pi), i,
        velo_dtype_load_i64(a->data, a->dtype, pj), j);
}

/**
 * @brief `a.argmax()`: the row-major position of the first maximum of @p a
 *        (of the first NaN, when one is present, as numpy and torch answer).
 *        VELO_TENSOR_KERN_EMPTY for a tensor with no element.
 */
static inline velo_tensor_kern_t
velo_tensor_argmax(const velo_tensor_ref_t *a, int64_t *out)
{
    int64_t n = velo_tensor_elems(a->shape, a->ndim);
    bool contig = velo_tensor_ref_contiguous(a);
    int64_t best = 0;
    if (n < 0) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    if (n == 0) {
        return VELO_TENSOR_KERN_EMPTY;
    }
    for (int64_t k = 1; k < n; k++) {
        if (velo_tensor_rank_before(a, contig, k, best)) {
            best = k;
        }
    }
    *out = best;
    return VELO_TENSOR_KERN_OK;
}

/** @brief `a.max()` of a float-format @p a: the element argmax names. */
static inline velo_tensor_kern_t
velo_tensor_max_f(const velo_tensor_ref_t *a, double *out)
{
    int64_t at = 0;
    velo_tensor_kern_t st = velo_tensor_argmax(a, &at);
    if (st == VELO_TENSOR_KERN_OK) {
        *out = velo_dtype_load_f64(
            a->data, a->dtype,
            (size_t)velo_tensor_lin(a, at, velo_tensor_ref_contiguous(a)));
    }
    return st;
}

/** @brief `a.max()` of an integer-format @p a. */
static inline velo_tensor_kern_t
velo_tensor_max_i(const velo_tensor_ref_t *a, int64_t *out)
{
    int64_t at = 0;
    velo_tensor_kern_t st = velo_tensor_argmax(a, &at);
    if (st == VELO_TENSOR_KERN_OK) {
        *out = velo_dtype_load_i64(
            a->data, a->dtype,
            (size_t)velo_tensor_lin(a, at, velo_tensor_ref_contiguous(a)));
    }
    return st;
}

/** @brief top_k's operand rule, the one copy both backends' wrappers check
 * before they allocate k positions and the kernel checks again: a rank-1
 * tensor and `0 <= k <= len`. */
static inline velo_tensor_kern_t
velo_tensor_top_k_check(const velo_tensor_ref_t *a, int64_t k)
{
    if (a->ndim != 1 || velo_tensor_elems(a->shape, 1) < 0) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    if (k < 0 || k > a->shape[0]) {
        return VELO_TENSOR_KERN_K_RANGE;
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief `a.top_k(k)`: the positions of the @p k largest elements of the
 *        rank-1 @p a, largest first, written to @p out.
 *
 * The order is velo_tensor_rank_before's: a NaN above every number, and
 * equal values (ties) in increasing position, so the answer is one list, not
 * one of several. Selection keeps the best k in @p out as a binary heap
 * (O(n log k)), then sorts them. VELO_TENSOR_KERN_K_RANGE when k is below 0
 * or above the length.
 */
static inline velo_tensor_kern_t
velo_tensor_top_k(const velo_tensor_ref_t *a, int64_t k, int64_t *out)
{
    int64_t n;
    bool contig;
    int64_t size = 0;
    velo_tensor_kern_t st = velo_tensor_top_k_check(a, k);
    if (st != VELO_TENSOR_KERN_OK) {
        return st;
    }
    n = a->shape[0];
    if (k == 0) {
        return VELO_TENSOR_KERN_OK;
    }
    contig = velo_tensor_ref_contiguous(a);
    /* out[0..size) is a heap with the WORST kept position at the root. */
    for (int64_t p = 0; p < n; p++) {
        int64_t c;
        if (size < k) {
            c = size++;
            out[c] = p;
            while (c > 0) {
                int64_t up = (c - 1) / 2;
                if (!velo_tensor_rank_before(a, contig, out[up], out[c])) {
                    break;
                }
                int64_t t = out[up];
                out[up] = out[c];
                out[c] = t;
                c = up;
            }
            continue;
        }
        if (!velo_tensor_rank_before(a, contig, p, out[0])) {
            continue;
        }
        out[0] = p;
        c = 0;
        for (;;) {
            int64_t l = 2 * c + 1;
            int64_t r = l + 1;
            int64_t w = c;
            if (l < size &&
                velo_tensor_rank_before(a, contig, out[w], out[l])) {
                w = l;
            }
            if (r < size &&
                velo_tensor_rank_before(a, contig, out[w], out[r])) {
                w = r;
            }
            if (w == c) {
                break;
            }
            int64_t t = out[w];
            out[w] = out[c];
            out[c] = t;
            c = w;
        }
    }
    /* Heap-sort in place: the worst goes to the end each round. */
    for (int64_t end = size - 1; end > 0; end--) {
        int64_t t = out[0];
        int64_t c = 0;
        out[0] = out[end];
        out[end] = t;
        for (;;) {
            int64_t l = 2 * c + 1;
            int64_t r = l + 1;
            int64_t w = c;
            if (l < end && velo_tensor_rank_before(a, contig, out[w], out[l])) {
                w = l;
            }
            if (r < end && velo_tensor_rank_before(a, contig, out[w], out[r])) {
                w = r;
            }
            if (w == c) {
                break;
            }
            t = out[w];
            out[w] = out[c];
            out[c] = t;
            c = w;
        }
    }
    return VELO_TENSOR_KERN_OK;
}

/**
 * @brief `out = a.normalize(eps=e)`: each lane along the last axis of a
 *        rank-1 or rank-2 @p a divided by `max(sqrt(sum(x * x)), eps)`,
 *        torch's `F.normalize` (p = 2). The sum is one binary64 in increasing
 *        position; each element is rounded once at the store.
 */
static inline velo_tensor_kern_t
velo_tensor_normalize(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                      double eps)
{
    int64_t axis = a->ndim - 1;
    int64_t nlanes;
    int64_t len;
    int64_t ls;
    int64_t es;
    int64_t onl;
    int64_t olen;
    int64_t ols;
    int64_t oes;
    if (!velo_tensor_ref_agrees(out, a) ||
        velo_tensor_elems(a->shape, a->ndim) < 0 ||
        !velo_tensor_lanes(a, axis, &nlanes, &len, &ls, &es) ||
        !velo_tensor_lanes(out, axis, &onl, &olen, &ols, &oes)) {
        return VELO_TENSOR_KERN_SHAPE;
    }
    for (int64_t l = 0; l < nlanes; l++) {
        int64_t base = a->off + l * ls;
        int64_t obase = out->off + l * ols;
        double acc = 0.0;
        double denom;
        for (int64_t j = 0; j < len; j++) {
            double x =
                velo_dtype_load_f64(a->data, a->dtype, (size_t)(base + j * es));
            acc += x * x;
        }
        denom = sqrt(acc);
        if (!(denom >= eps)) {
            denom = denom != denom ? denom : eps;
        }
        for (int64_t j = 0; j < len; j++) {
            double v = velo_dtype_load_f64(a->data, a->dtype,
                                           (size_t)(base + j * es)) /
                       denom;
            velo_lang_trap_t t = velo_lang_trap_check(v);
            if (t != VELO_LANG_TRAP_NONE) {
                return velo_tensor_kern_of_trap(t);
            }
            velo_dtype_store_f64(out->data, out->dtype,
                                 (size_t)(obase + j * oes), v);
        }
    }
    return VELO_TENSOR_KERN_OK;
}

/** The `eps` `normalize` uses when the program gives none: torch's 1e-12. */
#define VELO_TENSOR_NORMALIZE_EPS 1e-12

/**
 * @brief The `eps` `rms_norm` uses when the program gives none: the storage
 *        format's machine epsilon, which is torch's default
 *        (`torch.finfo(dtype).eps`). Both backends read it at compile time.
 */
static inline double
velo_tensor_rms_default_eps(velo_dtype_t dt)
{
    switch (dt) {
    case VELO_DTYPE_F16:
        return 0.0009765625;
    case VELO_DTYPE_BF16:
        return 0.0078125;
    case VELO_DTYPE_F32:
        return 1.1920928955078125e-07;
    default:
        return 2.220446049250313e-16;
    }
}

/** The `eps` `layer_norm` uses when the program gives none: torch's 1e-5. */
#define VELO_TENSOR_LAYER_NORM_EPS 1e-5

#endif /* VELO_LANG_TENSORKERN_NN_H */
