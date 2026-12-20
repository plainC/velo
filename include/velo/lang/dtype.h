/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file dtype.h
 * @brief STORAGE element formats and the conversions that reach them: the one
 *        copy both backends and the emitted C include.
 *
 * A dtype is a **storage format, not a scalar type**. Reading an element WIDENS
 * to one of velo's two existing compute scalars — `float` (C `double`) or `int`
 * (C `int64_t`) — and writing NARROWS back. There is no new arithmetic, no new
 * literal syntax, no new promotion lattice, and above all no new scalar in the
 * type system: that is the no-boxing invariant's cousin, and `docs/tensor-
 * design.md` states it as the defining constraint of the phase. `F16` and
 * `BF16` are convert-on-access formats; nothing computes in them.
 *
 * WHY A LEAF C HEADER, and not two implementations. The bytecode VM's element
 * accessor and the C backend's emitted accessor must produce the SAME bits for
 * the same double, and this project's costliest recorded defect class is a
 * silent VM/native disagreement that fails no test. `int_ops.h` is the
 * precedent (the `//`, `%`, `**` semantics both backends call rather than
 * reimplement) and `bitops.h` is the model for the dispatch (see below). Like
 * both, everything here is `static inline` over fixed-width types, so the
 * header adds no link-time dependency and belongs to no layer.
 *
 * WHY THE `#if` LIVES HERE rather than in the language: the C backend's output
 * is compiled LATER, by the user's compiler, which need not be the one that
 * built velo. A language-level compiler predicate would bake in the wrong
 * answer. (bitops.h carries the same paragraph, for the same reason.)
 *
 * ALL FUNCTIONS ARE TOTAL — every input has a defined answer, including an
 * invalid or reserved dtype id and a mismatched accessor family (see
 * velo_dtype_load_f64). No undefined behaviour, no precondition a caller has to
 * remember. That posture is inherited from bitops.h, where a "must not be zero"
 * wrapper was judged to push the hazard onto every caller.
 *
 * @note Define @c VELO_DTYPE_FORCE_SOFTWARE before including to compile the
 *       portable F32 arm even where the compiler's own conversion would serve.
 *       It is not a tuning knob — it is how `test_dtype` executes the software
 *       arm, which on every machine this project builds on would otherwise be
 *       dead code. `VELO_BITOPS_FORCE_SOFTWARE` is the precedent.
 */
#ifndef VELO_LANG_DTYPE_H
#define VELO_LANG_DTYPE_H

#include <stdbool.h>
#include <stddef.h> /* size_t (element indices), NULL */
#include <stdint.h>
#include <string.h> /* memcpy: the portable float<->bits pun, and every
                     * element access (a storage block is byte-addressed and
                     * carries no alignment promise). */

/* NOTE what is NOT here: the name -> dtype LOOKUP, and the dtype -> velo
 * compute type mapping. Both are `velo_lang_dtype_*` in velo/lang/typecheck.h,
 * because both are questions only the COMPILER asks — generated code embeds a
 * dtype id as a constant and never spells one, so a strcmp loop over this table
 * in every emitted translation unit would be pure weight. The table itself
 * stays here, single-sourced, and that side reads it. */

/**
 * @brief A storage element format.
 *
 * THE LAYOUT IS BANDED AND LEAVES ROOM ON PURPOSE — floats in [0, 8), integers
 * in [8, 16). What the headroom buys is that a format added later does not
 * RENUMBER the ones beside it: a dtype id is a compile-time constant that T3's
 * emitted C will embed, so renumbering would put a velo binary out of step with
 * C an earlier one emitted. The banding keeps that headroom in the place each
 * family will actually grow into, and it makes the table readable — but it is
 * documentation, not a predicate: `velo_dtype_is_float` reads the CLASS, so a
 * reserved id in the float band is not mistaken for a format.
 *
 * DEFERRED FROM v1, with the reason each is not merely "one more row":
 *
 * - **FP8** — there are TWO incompatible formats in production use (`e4m3` and
 *   `e5m2`, and `e4m3` has vendor variants that disagree about whether the
 *   all-ones exponent means Inf or an extra finite binade). Picking one
 *   silently would bake a wrong answer into stored data; carrying both is a
 *   surface decision, not a conversion one. Reserved ids 4-7.
 * - **INT4** — sub-byte, so it changes the BLOCK LAYOUT rather than just the
 *   accessor: `velo_dtype_size` stops being expressible in whole bytes, and
 *   every stride, offset and allocation in T3 would have to learn about
 *   nibble packing. That belongs in the phase that owns the block. Reserved
 *   ids 14-15, alongside the unsigned widths U32/U64 (U64 would not widen to
 *   `int` exactly).
 */
typedef enum {
    VELO_DTYPE_F64 =
        0, /**< IEEE binary64. The compute format; no conversion. */
    VELO_DTYPE_F32 = 1, /**< IEEE binary32. */
    VELO_DTYPE_F16 = 2, /**< IEEE binary16 (5-bit exponent, 10-bit mantissa). */
    VELO_DTYPE_BF16 = 3, /**< bfloat16 (8-bit exponent, 7-bit mantissa). */
    /* The float band's headroom: FP8 e4m3 / e5m2 and successors. NAMED rather
     * than left as a comment, so the reservation lives in the TYPE — a reader
     * sees it, and a caller (a test, a deserializer, a T3 descriptor read back
     * from emitted C) can legally spell an id that is not yet a format. Each
     * answers "not a dtype" through the ordinary table. */
    VELO_DTYPE_RESERVED_4 = 4,
    VELO_DTYPE_RESERVED_5 = 5,
    VELO_DTYPE_RESERVED_6 = 6,
    VELO_DTYPE_RESERVED_7 = 7,
    VELO_DTYPE_I64 = 8,  /**< signed two's-complement, 64-bit. */
    VELO_DTYPE_I32 = 9,  /**< signed two's-complement, 32-bit. */
    VELO_DTYPE_I16 = 10, /**< signed two's-complement, 16-bit. */
    VELO_DTYPE_I8 = 11,  /**< signed two's-complement, 8-bit. */
    VELO_DTYPE_U8 = 12,  /**< unsigned, 8-bit. */
    VELO_DTYPE_U16 = 13, /**< unsigned, 16-bit (16-bit images, depth maps). */
    /* The integer band's headroom: U32 / U64 / INT4 — see above. */
    VELO_DTYPE_RESERVED_14 = 14,
    VELO_DTYPE_RESERVED_15 = 15,
    VELO_DTYPE_LIMIT = 16 /**< one past the last id an enumeration may reach. */
} velo_dtype_t;

/** The velo compute scalar a dtype widens to. */
typedef enum {
    VELO_DTYPE_CLASS_NONE = 0, /**< an invalid or reserved id. */
    VELO_DTYPE_CLASS_FLOAT,    /**< widens to velo `float` (C `double`). */
    VELO_DTYPE_CLASS_INT       /**< widens to velo `int` (C `int64_t`). */
} velo_dtype_class_t;

/**
 * @brief Everything the rest of this header knows about a dtype, in ONE row.
 *
 * Name, width and class come from a single switch below rather than three
 * parallel switches, because three would be three things to keep in step and
 * nothing would catch a drift between them.
 */
typedef struct {
    const char *name;       /**< the surface spelling, NULL if not a dtype. */
    uint8_t size;           /**< bytes per element, 0 if not a dtype. */
    velo_dtype_class_t cls; /**< which compute scalar it widens to. */
} velo_dtype_info_t;

/** @brief The one dtype table. Unknown/reserved ids yield an all-zero row. */
static inline velo_dtype_info_t
velo_dtype_info(velo_dtype_t d)
{
    velo_dtype_info_t r;
    r.name = NULL;
    r.size = 0;
    r.cls = VELO_DTYPE_CLASS_NONE;
    switch (d) {
    case VELO_DTYPE_F64:
        r.name = "F64";
        r.size = 8;
        r.cls = VELO_DTYPE_CLASS_FLOAT;
        break;
    case VELO_DTYPE_F32:
        r.name = "F32";
        r.size = 4;
        r.cls = VELO_DTYPE_CLASS_FLOAT;
        break;
    case VELO_DTYPE_F16:
        r.name = "F16";
        r.size = 2;
        r.cls = VELO_DTYPE_CLASS_FLOAT;
        break;
    case VELO_DTYPE_BF16:
        r.name = "BF16";
        r.size = 2;
        r.cls = VELO_DTYPE_CLASS_FLOAT;
        break;
    case VELO_DTYPE_I64:
        r.name = "I64";
        r.size = 8;
        r.cls = VELO_DTYPE_CLASS_INT;
        break;
    case VELO_DTYPE_I32:
        r.name = "I32";
        r.size = 4;
        r.cls = VELO_DTYPE_CLASS_INT;
        break;
    case VELO_DTYPE_I16:
        r.name = "I16";
        r.size = 2;
        r.cls = VELO_DTYPE_CLASS_INT;
        break;
    case VELO_DTYPE_I8:
        r.name = "I8";
        r.size = 1;
        r.cls = VELO_DTYPE_CLASS_INT;
        break;
    case VELO_DTYPE_U8:
        r.name = "U8";
        r.size = 1;
        r.cls = VELO_DTYPE_CLASS_INT;
        break;
    case VELO_DTYPE_U16:
        r.name = "U16";
        r.size = 2;
        r.cls = VELO_DTYPE_CLASS_INT;
        break;
    case VELO_DTYPE_LIMIT:
    default:
        break;
    }
    return r;
}

/** @brief Bytes per element; 0 for an invalid or reserved id. */
static inline size_t
velo_dtype_size(velo_dtype_t d)
{
    return (size_t)velo_dtype_info(d).size;
}

/** @brief The surface spelling ("F32"); NULL for an invalid or reserved id. */
static inline const char *
velo_dtype_name(velo_dtype_t d)
{
    return velo_dtype_info(d).name;
}

/** @brief Which compute scalar @p d widens to. */
static inline velo_dtype_class_t
velo_dtype_class(velo_dtype_t d)
{
    return velo_dtype_info(d).cls;
}

/** @brief Whether @p d names a dtype at all (a reserved id does not). */
static inline bool
velo_dtype_valid(velo_dtype_t d)
{
    return velo_dtype_info(d).cls != VELO_DTYPE_CLASS_NONE;
}

/** @brief Whether @p d is a float format. Reads the CLASS rather than the band
 * bounds, so a reserved id inside the float band answers false. */
static inline bool
velo_dtype_is_float(velo_dtype_t d)
{
    return velo_dtype_class(d) == VELO_DTYPE_CLASS_FLOAT;
}

/* ------------------------------------------------------------------------ */
/* The storage BLOCK: alignment, the length ceiling, and the byte size.      */
/* ------------------------------------------------------------------------ */

/**
 * @brief Alignment, in bytes, of every `Array` / `Tensor` storage block.
 *
 * 64 is a cache line on every target this project builds for, and it is what
 * T5's kernels will assume when they reach for a vector load — an unaligned
 * one is a correctness question on some ISAs and a speed question on the rest.
 * Fixed rather than per-dtype because the block's address must not depend on
 * the format stored in it: a reinterpretation (T4's views) keeps the base.
 */
#define VELO_ARRAY_ALIGN 64u

/**
 * @brief The most elements one storage block may hold.
 *
 * A SANITY BOUND, not a policy: 2^28 elements is 2 GiB at F64, so a program
 * that asks for more has almost certainly computed a length rather than chosen
 * one, and saying so at the length is far better than an OOM report inside an
 * allocator. It also keeps `n * velo_dtype_size(d)` clear of overflow in
 * `size_t` on every hosted target, which is what lets velo_array_bytes be
 * total.
 *
 * BOTH BACKENDS READ THIS ONE CONSTANT — the checker for a static length, the
 * VM and the emitted C for a dynamic one — so a length legal on one side
 * cannot be a fault on the other.
 */
#define VELO_ARRAY_MAX_LEN (INT64_C(1) << 28)

/**
 * @brief Bytes the block for @p n elements of @p d occupies, or 0 if that is
 *        not a legal block (an invalid/reserved dtype, or a length outside
 *        0..VELO_ARRAY_MAX_LEN).
 *
 * AN EMPTY BLOCK (@p n 0) STILL OCCUPIES ONE ELEMENT, so its base is a real,
 * aligned pointer every NULL-refusing reader accepts; no index reaches that
 * element (every extent bound is 0), and every walk runs to the element
 * count, never to the bytes.
 *
 * TOTAL, like everything else here: 0 is the single "no" answer, and every
 * caller tests it. That is what makes the same rule reachable from the
 * checker, the VM and the emitted C without three spellings of the bound.
 *
 * WHY THE BLOCK LAYOUT LIVES IN THE DTYPE HEADER. It is the one leaf all three
 * already include for storage, and the arithmetic is a pure function of the
 * per-dtype row above — putting it anywhere else would mean a second file that
 * has to be kept in step with `velo_dtype_size`. The header's own INT4 note
 * says the sub-byte formats will change this arithmetic; when they land, they
 * change it HERE, in one place, rather than in a VM copy and an emitted-C copy.
 */
static inline size_t
velo_array_bytes(velo_dtype_t d, int64_t n)
{
    size_t esz = velo_dtype_size(d);
    if (esz == 0 || n < 0 || n > VELO_ARRAY_MAX_LEN) {
        return 0;
    }
    return (size_t)(n > 0 ? n : 1) * esz;
}

/* ------------------------------------------------------------------------ */
/* SHAPE, STRIDES AND THE ONE INDEX RULE.               */
/* ------------------------------------------------------------------------ */

/**
 * @brief The most axes one tensor may have.
 *
 * A PRACTICAL BOUND, chosen rather than defaulted. 8 covers every shape the
 * workloads this epic exists for actually write — NCHW (4), a 3-D convolution
 * weight (5), attention scores with a batch and a head axis (4-5) — with
 * headroom, and it is what makes the shape and stride vectors INLINE in every
 * struct that carries them (`velo_lang_array`, `velo_cgarray`, the two type
 * descriptors). That is the whole reason it is small: an inline vector needs no
 * second ownership pool, no OOM path, and no lifetime argument on a public
 * descriptor both backends navigate.
 *
 * Rank 0 (a scalar tensor) is NOT in the language: velo already has `float` and
 * `int`, and a zero-rank tensor would be a second spelling of a scalar. Every
 * tensor here has rank >= 1, which is also what makes `Array[T]` the rank-1
 * member of the same family rather than a separate type.
 */
#define VELO_TENSOR_MAX_RANK 8

/**
 * @brief Total elements in @p shape, or -1 when the shape is not a legal one
 *        (bad rank, a negative extent, or a product past
 *        @ref VELO_ARRAY_MAX_LEN).
 *
 * TOTAL, and -1 is the single "no": an extent of 0 is legal and makes the
 * tensor EMPTY (0 elements), numpy's posture. The two compose: the block for
 * a shape is `velo_array_bytes(d, velo_tensor_elems(…))`, which is 0 exactly
 * when either half says no. The product is accumulated against the cap on
 * every step, so it cannot overflow before it is rejected.
 */
static inline int64_t
velo_tensor_elems(const int64_t *shape, uint8_t ndim)
{
    int64_t n = 1;
    if (shape == NULL || ndim == 0 || ndim > VELO_TENSOR_MAX_RANK) {
        return -1;
    }
    for (uint8_t i = 0; i < ndim; i++) {
        if (shape[i] < 0 || shape[i] > VELO_ARRAY_MAX_LEN) {
            return -1;
        }
        n *= shape[i];
        if (n > VELO_ARRAY_MAX_LEN) {
            return -1;
        }
    }
    return n;
}

/**
 * @brief Fill @p out with the ROW-MAJOR (C-order) strides of @p shape, in
 *        ELEMENTS.
 *
 * Elements, never bytes: the element accessors below are indexed in elements
 * (`velo_dtype_load_f64` takes an element index), so a byte stride would need
 * a division by the dtype size at every access and would stop being valid the
 * day a sub-byte format lands. @p shape must already have passed
 * velo_tensor_elems.
 */
static inline void
velo_tensor_row_major_strides(const int64_t *shape, uint8_t ndim, int64_t *out)
{
    int64_t s = 1;
    uint8_t i = ndim;
    while (i > 0) {
        i--;
        out[i] = s;
        s *= shape[i];
    }
}

/**
 * @brief Is the view described by @p shape / @p strides laid out contiguously
 *        in row-major order?
 *
 * The ONE contiguity rule, and it has exactly one consumer today — `reshape`,
 * which reinterprets a run of elements and therefore cannot describe the result
 * of a transpose with any stride vector. A dimension of extent 1 is skipped:
 * its stride is unobservable (no index but 0 is in range), so demanding a
 * particular value there would reject views that are contiguous in every sense
 * that can be measured.
 */
static inline bool
velo_tensor_contiguous(const int64_t *shape, const int64_t *strides,
                       uint8_t ndim)
{
    int64_t s = 1;
    uint8_t i = ndim;
    if (ndim == 0 || ndim > VELO_TENSOR_MAX_RANK) {
        /* TOTAL over the rank, velo_tensor_elems's posture — "no" is the safe
         * answer here, since the one consumer that acts on `true` (reshape)
         * reinterprets a run of elements. It became load-bearing when T5's
         * kernels started asking about an arbitrary ref rather than about a
         * descriptor the checker had already bounded. */
        return false;
    }
    while (i > 0) {
        i--;
        if (shape[i] != 1 && strides[i] != s) {
            return false;
        }
        s *= shape[i];
    }
    return true;
}

/**
 * @brief Is [@p lo, @p hi) a non-empty sub-range of an axis of extent
 *        @p extent0 — the rule `t.slice[lo, hi]()` is checked by?
 *
 * THE ONE SLICE RANGE RULE, and it is a function for the reason the index rule
 * is: it has THREE readers on TWO axes — the checker (where every bound folds,
 * so a violation is a compile error), the VM's `velo_lang_array_slice` and the
 * emitted C's `velo_cgarray_slice` — and a per-axis slice will add more. Three
 * inline copies of one comparison chain across a checker/runtime and a
 * VM/native split is precisely the drift shape this project treats as a defect.
 */
static inline bool
velo_tensor_slice_ok(int64_t extent0, int64_t lo, int64_t hi)
{
    return lo >= 0 && hi > lo && hi <= extent0;
}

/**
 * @brief Resolve the multi-index @p idx (@p ndim components) against @p shape /
 *        @p strides into an ELEMENT offset from the block's base, starting at
 *        @p base_off.
 *
 * THE ONE INDEX RULE. The VM's `velo_lang_tensor_*` and the emitted C's
 * `velo_cgarray_*` both call this and neither spells the arithmetic itself,
 * which is the same discipline `velo_array_bytes` established for the block
 * layout: a backend divergence here would be an out-of-bounds write on one side
 * and a correct program on the other, and this project's costliest recorded
 * defect class is exactly a silent VM/native disagreement.
 *
 * A NEGATIVE component counts from the end of ITS OWN axis, which is the rank-1
 * rule (`a[-1]`) applied per axis rather than a second convention.
 *
 * @return false when any component is out of range for its axis (the caller
 *         raises the positioned fault); @p out is then untouched.
 */
static inline bool
velo_tensor_offset(const int64_t *shape, const int64_t *strides, uint8_t ndim,
                   int64_t base_off, const int64_t *idx, int64_t *out)
{
    int64_t off = base_off;
    for (uint8_t i = 0; i < ndim; i++) {
        int64_t k = idx[i];
        if (k < 0) {
            k += shape[i];
        }
        if (k < 0 || k >= shape[i]) {
            return false;
        }
        off += k * strides[i];
    }
    *out = off;
    return true;
}

/**
 * @brief Does @p p satisfy the storage-block alignment contract
 *        (@ref VELO_ARRAY_ALIGN)?
 *
 * ONE PREDICATE, asserted at BOTH block minters that a boundary crossing goes
 * through — the VM's @c velo_lang_array_copy and the emitted C's
 * @c velo_cgarray_copy. The alignment is not decoration: T5's
 * kernels and the `_accel` delegate are specified against it (this header's
 * @ref VELO_ARRAY_ALIGN comment says why), and the accel arm's own guard tests
 * only the ELEMENT size — 4 or 8 bytes — so a block that lost the 64-byte
 * promise still passes it and simply runs slower or, on a stricter ISA,
 * faults somewhere with no trace back to the allocation that caused it.
 * Asserting at the mint is where the cause is still visible.
 *
 * A predicate rather than two inline `%` tests for this project's standing
 * reason: two copies of one condition on two backends is the drift shape, and
 * there is nothing to drift if there is one copy.
 */
static inline bool
velo_array_block_aligned(const void *p)
{
    return ((uintptr_t)p % (uintptr_t)VELO_ARRAY_ALIGN) == 0;
}

/**
 * @brief Materialize the block described by @p src / @p shape / @p strides /
 *        @p base_off — which may be a strided, offset ZERO-COPY VIEW — into
 *        @p dst as a COMPACT, row-major, offset-0 block of the same shape and
 *        the same dtype @p d.
 *
 * THE ONE CROSS-BOUNDARY MATERIALIZATION RULE (the T3 crossing
 * fence). An `Array`/`Tensor` that crosses a task boundary is deep-copied, and
 * both backends copy it through here: the VM's @c velo_lang_array_copy and the
 * emitted C's @c velo_cgarray_copy. Neither spells the walk itself, for the
 * reason @ref velo_tensor_offset and @ref velo_array_bytes are functions — a
 * divergence here would be two backends disagreeing about the CONTENTS of a
 * crossed tensor, which is this project's costliest recorded defect class.
 *
 * THE COPY IS COMPACTED, DELIBERATELY. A view borrows a block it does not
 * own, so copying one by descriptor would hand the consumer a borrowed
 * pointer into memory the producer is about to free; and copying the WHOLE
 * underlying block is not expressible from a view's descriptor, which records
 * the view's extents and nothing about the base. So the copy is a fresh base
 * of exactly this view's shape, row-major, offset 0.
 *
 * IT IS OBSERVABLE IN EXACTLY ONE WAY, and pretending otherwise is wrong.
 * Every VALUE read — `a[i, j]`, `len(a)`, a
 * further transpose / slice, a kernel — is defined in terms of shape and the
 * index rule, both preserved, and nothing in the surface reports a stride. But
 * @ref velo_tensor_contiguous is surface-visible through `reshape`, which
 * refuses a non-contiguous source: a transposed view CANNOT be reshaped, and
 * the same view CAN be after it has crossed a task boundary. BOTH BACKENDS
 * AGREE (it is a property of the copy, not a divergence), and it is arguably
 * the right semantics — a copy is a base — but it is a language-visible
 * consequence, so docs/lang/README.md states it rather than this comment
 * denying it.
 *
 * Element BYTES are copied verbatim, never widened through a compute scalar:
 * an `Array[F16]`/`[BF16]` round-trips its exact stored bits, and an integer
 * format is not laundered through a `double`.
 *
 * @return false (copying nothing) when the shape is not a legal block for @p d
 *         (@ref velo_array_bytes answers 0), on a NULL
 *         side, or when the descriptor indexes out of its own extents — the
 *         caller's failure path, never a partial copy it could mistake for a
 *         value.
 */
static inline bool
velo_tensor_pack(unsigned char *dst, const unsigned char *src, velo_dtype_t d,
                 const int64_t *shape, const int64_t *strides, int64_t base_off,
                 uint8_t ndim)
{
    size_t esz = velo_dtype_size(d);
    int64_t n = velo_tensor_elems(shape, ndim);
    if (dst == NULL || src == NULL || esz == 0 || velo_array_bytes(d, n) == 0) {
        return false;
    }
    if (base_off == 0 && velo_tensor_contiguous(shape, strides, ndim)) {
        /* A base block (and any view that is contiguous from element 0) is
         * one memcpy — the overwhelmingly common crossing. */
        memcpy(dst, src, (size_t)n * esz);
        return true;
    }
    int64_t idx[VELO_TENSOR_MAX_RANK];
    for (uint8_t i = 0; i < ndim; i++) {
        idx[i] = 0;
    }
    for (int64_t k = 0; k < n; k++) {
        int64_t off = 0;
        if (!velo_tensor_offset(shape, strides, ndim, base_off, idx, &off)) {
            return false;
        }
        memcpy(dst + (size_t)k * esz, src + (size_t)off * esz, esz);
        /* Row-major odometer: the LAST axis moves fastest, which is what makes
         * the destination's own layout row-major by construction rather than
         * by a second stride computation. */
        for (uint8_t ax = ndim; ax > 0;) {
            ax--;
            idx[ax]++;
            if (idx[ax] < shape[ax]) {
                break;
            }
            idx[ax] = 0;
        }
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* IEEE binary64 <-> its bit pattern.                                        */
/* ------------------------------------------------------------------------ */

/** @brief The bit pattern of @p v. `memcpy` is the one portable pun (a union
 * would work under C11 too, but memcpy needs no aliasing argument and every
 * compiler folds it to a register move). */
static inline uint64_t
velo_dtype_f64_bits(double v)
{
    uint64_t b;
    memcpy(&b, &v, sizeof b);
    return b;
}

/** @brief The double with bit pattern @p b. */
static inline double
velo_dtype_f64_from_bits(uint64_t b)
{
    double v;
    memcpy(&v, &b, sizeof v);
    return v;
}

/* ------------------------------------------------------------------------ */
/* The narrowing / widening kernel, in software, parameterised by format.    */
/* ------------------------------------------------------------------------ */

/**
 * @brief Narrow an IEEE binary64 to a smaller binary interchange format.
 *
 * @param v         the value to narrow.
 * @param exp_bits  exponent field width of the target (5 = F16, 8 = BF16/F32).
 * @param mant_bits stored mantissa width of the target (10, 7, 23).
 * @return the target's bits, right-aligned in a uint32_t.
 *
 * **ROUND TO NEAREST, TIES TO EVEN**, in ONE step from the binary64 input.
 * That single step is the whole reason this is parameterised rather than
 * written twice: narrowing via `float` first would round TWICE, and a double
 * rounding disagrees with the correctly-rounded answer for exactly the inputs
 * that sit near a tie — the class a test corpus is least likely to contain and
 * a numeric kernel is most likely to hit.
 *
 * IN PARTICULAR, BF16 NARROWING IS **NOT** A TRUNCATION of the top 16 bits.
 * Truncation is a common shortcut and it is a different function: it is biased
 * toward zero and loses half an ulp on average. The familiar "top 16 bits of an
 * f32, rounded to nearest even" rule is the special case of this one for values
 * already exactly representable in binary32.
 *
 * Every special case is explicit and total: signed zero survives, Inf survives,
 * a NaN keeps the top @p mant_bits of its payload and is QUIETED (and forced
 * non-zero, so a NaN can never narrow into an Inf), a value too large rounds to
 * Inf, and a value too small rounds to a target subnormal or to a signed zero.
 */
static inline uint32_t
velo_dtype_pack_binary(double v, unsigned exp_bits, unsigned mant_bits)
{
    uint64_t bits = velo_dtype_f64_bits(v);
    uint32_t sign = (uint32_t)(bits >> 63);
    uint32_t exp64 = (uint32_t)((bits >> 52) & 0x7ffu);
    uint64_t man64 = bits & UINT64_C(0xfffffffffffff);
    uint32_t emax = (1u << exp_bits) - 1u;
    int32_t bias = (int32_t)((1u << (exp_bits - 1u)) - 1u);
    uint32_t sbit = sign << (exp_bits + mant_bits);
    uint64_t sig;
    int32_t e;
    int32_t emin;
    int32_t e_eff;
    unsigned shift;
    uint64_t m;
    uint64_t rem;
    uint64_t half;
    int32_t efield;

    if (exp64 == 0x7ffu) {
        if (man64 == 0) {
            return sbit | (emax << mant_bits); /* Inf */
        }
        /* NaN: keep the leading payload bits, force quiet, and never let the
         * payload land on zero (which would spell Inf). */
        return sbit | (emax << mant_bits) |
               (uint32_t)(man64 >> (52u - mant_bits)) |
               (1u << (mant_bits - 1u));
    }
    if (exp64 == 0) {
        if (man64 == 0) {
            return sbit; /* signed zero */
        }
        /* A binary64 subnormal. Its magnitude is below 2^-1022, so it is far
         * under every target's smallest subnormal; the generic path below
         * reaches zero for it, and does so without a special case. */
        sig = man64;
        e = -1022;
    } else {
        sig = man64 | (UINT64_C(1) << 52);
        e = (int32_t)exp64 - 1023;
    }
    /* value = sig * 2^(e - 52), with sig's leading bit at position 52 for a
     * normal input. */

    emin = 1 - bias; /* the target's smallest NORMAL exponent */
    e_eff = e < emin ? emin : e;
    shift = (unsigned)(52 - (int32_t)mant_bits + (e_eff - e));
    if (shift > 54u) {
        /* sig < 2^53, so everything at or beyond this shift is strictly less
         * than half a quantum and rounds to zero. Clamping keeps the shifts
         * below 64 (a wider shift is undefined) without changing the answer. */
        shift = 54u;
    }

    m = sig >> shift;
    rem = sig & ((UINT64_C(1) << shift) - 1u);
    half = UINT64_C(1) << (shift - 1u);
    if (rem > half || (rem == half && (m & 1u) != 0)) {
        m++;
    }

    if (e < emin) {
        /* Target subnormal. A carry out of the mantissa lands EXACTLY on the
         * smallest normal (exponent field 1, mantissa 0) by construction, so
         * the promotion needs no arm of its own. */
        return sbit | (uint32_t)m;
    }
    if ((m >> (mant_bits + 1u)) != 0) {
        m >>= 1; /* rounding carried into the next binade */
        e++;
    }
    efield = e + bias;
    if (efield >= (int32_t)emax) {
        return sbit | (emax << mant_bits); /* overflow rounds to Inf */
    }
    return sbit | ((uint32_t)efield << mant_bits) |
           (uint32_t)(m & ((UINT64_C(1) << mant_bits) - 1u));
}

/**
 * @brief Widen a smaller binary interchange format to IEEE binary64.
 *
 * EXACT for every finite value and for the infinities — binary64 has more range
 * and more precision than any format this header narrows to, so widening never
 * rounds. A NaN keeps its payload, shifted into the leading mantissa bits, and
 * is QUIETED: that is IEEE 754 `convertFormat` behaviour, and it also means a
 * signalling encoding sitting in raw storage can never escape into a double
 * register as a signalling NaN.
 *
 * @param bits      the source bits, right-aligned (as velo_dtype_pack_binary
 *                  produces them); bits above the format's width are ignored.
 */
static inline double
velo_dtype_unpack_binary(uint32_t bits, unsigned exp_bits, unsigned mant_bits)
{
    uint32_t emax = (1u << exp_bits) - 1u;
    uint32_t mmask = (1u << mant_bits) - 1u;
    int32_t bias = (int32_t)((1u << (exp_bits - 1u)) - 1u);
    uint64_t sign = (uint64_t)((bits >> (exp_bits + mant_bits)) & 1u);
    uint32_t efield = (bits >> mant_bits) & emax;
    uint32_t man = bits & mmask;
    int32_t e;

    if (efield == emax) {
        if (man == 0) {
            return velo_dtype_f64_from_bits((sign << 63) |
                                            (UINT64_C(0x7ff) << 52));
        }
        return velo_dtype_f64_from_bits((sign << 63) | (UINT64_C(0x7ff) << 52) |
                                        ((uint64_t)man << (52u - mant_bits)) |
                                        (UINT64_C(1) << 51));
    }
    if (efield == 0) {
        if (man == 0) {
            return velo_dtype_f64_from_bits(sign << 63); /* signed zero */
        }
        /* A source subnormal is a NORMAL binary64: shift its leading one up to
         * the implicit-bit position and pay for it in the exponent. Bounded by
         * mant_bits iterations, so no bit-scan dependency is worth taking. */
        e = 1 - bias;
        while ((man & (1u << mant_bits)) == 0) {
            man <<= 1;
            e--;
        }
        man &= mmask;
        return velo_dtype_f64_from_bits((sign << 63) |
                                        ((uint64_t)(uint32_t)(e + 1023) << 52) |
                                        ((uint64_t)man << (52u - mant_bits)));
    }
    e = (int32_t)efield - bias;
    return velo_dtype_f64_from_bits((sign << 63) |
                                    ((uint64_t)(uint32_t)(e + 1023) << 52) |
                                    ((uint64_t)man << (52u - mant_bits)));
}

/* ------------------------------------------------------------------------ */
/* Per-format conversions.                                                   */
/* ------------------------------------------------------------------------ */

/**
 * THE DISPATCH, and the one axis it has. F32 is the only format the COMPILER
 * can convert for us: `(float)v` and `(double)f` are correctly-rounded IEEE
 * conversions on any hosted implementation worth targeting, and they are one
 * instruction. So F32 takes them, and `VELO_DTYPE_FORCE_SOFTWARE` selects
 * velo_dtype_pack_binary/unpack_binary instead.
 *
 * That switch is what makes the software kernel TESTABLE against an
 * independent oracle rather than only against hand-written vectors: the
 * differential sweep in `test_dtype` compares the two F32 arms bit-for-bit over
 * a corpus, and the arm it validates is the SAME code F16 and BF16 run with
 * different (exp_bits, mant_bits). The hardware checks the algorithm; the
 * hand-written vectors check the parameters.
 *
 * F16 AND BF16 HAVE NO FAST ARM, deliberately. `_Float16` / `__fp16` / `__bf16`
 * exist on some compilers for some targets with different semantics for each,
 * and the emitted C is compiled by a compiler we do not choose. Element-at-a-
 * time is also the wrong place to buy speed for these: T5 owns the kernels, and
 * a vectorised f16 conversion is a property of the LOOP, not of this function.
 */
#if defined(VELO_DTYPE_FORCE_SOFTWARE)
#define VELO_DTYPE_SOFTWARE_F32 1
#endif

/** @brief Narrow to IEEE binary32; returns the bits. */
static inline uint32_t
velo_dtype_f32_from_f64(double v)
{
#if defined(VELO_DTYPE_SOFTWARE_F32)
    return velo_dtype_pack_binary(v, 8, 23);
#else
    float f = (float)v;
    uint32_t b;
    memcpy(&b, &f, sizeof b);
    return b;
#endif
}

/** @brief Widen IEEE binary32 bits to a double (exact). */
static inline double
velo_dtype_f32_to_f64(uint32_t bits)
{
#if defined(VELO_DTYPE_SOFTWARE_F32)
    return velo_dtype_unpack_binary(bits, 8, 23);
#else
    float f;
    memcpy(&f, &bits, sizeof f);
    return (double)f;
#endif
}

/** @brief Narrow to IEEE binary16 (round to nearest, ties to even). */
static inline uint16_t
velo_dtype_f16_from_f64(double v)
{
    return (uint16_t)velo_dtype_pack_binary(v, 5, 10);
}

/** @brief Widen IEEE binary16 to a double (exact). */
static inline double
velo_dtype_f16_to_f64(uint16_t h)
{
    return velo_dtype_unpack_binary(h, 5, 10);
}

/** @brief Narrow to bfloat16 (round to nearest, ties to even — NOT a
 * truncation of the top 16 bits; see velo_dtype_pack_binary). */
static inline uint16_t
velo_dtype_bf16_from_f64(double v)
{
    return (uint16_t)velo_dtype_pack_binary(v, 8, 7);
}

/** @brief Widen bfloat16 to a double (exact). */
static inline double
velo_dtype_bf16_to_f64(uint16_t b)
{
    return velo_dtype_unpack_binary(b, 8, 7);
}

/* ------------------------------------------------------------------------ */
/* Element access. The index is in ELEMENTS, never bytes.                    */
/* ------------------------------------------------------------------------ */

/**
 * INTEGER NARROWING WRAPS (two's complement), and the caller owns any policy
 * above that. It is the same call `int_ops.h` already made for velo's `int`
 * arithmetic — a fixed 64-bit int that wraps rather than raising — so a second
 * rule here would mean the language answered "what does overflow do?" two ways.
 *
 * The reason a TOTAL rule belongs at this level at all is that
 * `docs/tensor-design.md` puts the check at the CALLER: a write that breaks a
 * declared range is a compile error where the compiler can see it and a FAULT
 * where it cannot (the `DEC-4-FAULT-SEAM` precedent). A saturating or
 * faulting store here would either pre-empt that decision or duplicate it, and
 * a duplicated rule on two axes is the defect class this project pays most for.
 * So: this layer is total and silent, T3's write path is where a range is
 * enforced.
 */

/** @brief Read element @p index as velo `float`. Returns 0.0 for an integer or
 * invalid dtype — total by contract; the checker is what pairs an accessor with
 * a dtype, and it cannot produce a mismatched pair. */
static inline double
velo_dtype_load_f64(const void *base, velo_dtype_t d, size_t index)
{
    const unsigned char *p = (const unsigned char *)base;
    switch (d) {
    case VELO_DTYPE_F64: {
        double x;
        memcpy(&x, p + index * 8u, sizeof x);
        return x;
    }
    case VELO_DTYPE_F32: {
        uint32_t b;
        memcpy(&b, p + index * 4u, sizeof b);
        return velo_dtype_f32_to_f64(b);
    }
    case VELO_DTYPE_F16: {
        uint16_t h;
        memcpy(&h, p + index * 2u, sizeof h);
        return velo_dtype_f16_to_f64(h);
    }
    case VELO_DTYPE_BF16: {
        uint16_t h;
        memcpy(&h, p + index * 2u, sizeof h);
        return velo_dtype_bf16_to_f64(h);
    }
    default:
        return 0.0;
    }
}

/** @brief Write velo `float` @p v into element @p index. A no-op for an
 * integer or invalid dtype (see velo_dtype_load_f64 on totality). */
static inline void
velo_dtype_store_f64(void *base, velo_dtype_t d, size_t index, double v)
{
    unsigned char *p = (unsigned char *)base;
    switch (d) {
    case VELO_DTYPE_F64:
        memcpy(p + index * 8u, &v, sizeof v);
        break;
    case VELO_DTYPE_F32: {
        uint32_t b = velo_dtype_f32_from_f64(v);
        memcpy(p + index * 4u, &b, sizeof b);
        break;
    }
    case VELO_DTYPE_F16: {
        uint16_t h = velo_dtype_f16_from_f64(v);
        memcpy(p + index * 2u, &h, sizeof h);
        break;
    }
    case VELO_DTYPE_BF16: {
        uint16_t h = velo_dtype_bf16_from_f64(v);
        memcpy(p + index * 2u, &h, sizeof h);
        break;
    }
    default:
        break;
    }
}

/** @brief Read element @p index as velo `int`, sign-extending a signed format
 * and zero-extending `U8` and `U16`. Returns 0 for a float or invalid dtype
 * (see velo_dtype_load_f64 on totality). */
static inline int64_t
velo_dtype_load_i64(const void *base, velo_dtype_t d, size_t index)
{
    const unsigned char *p = (const unsigned char *)base;
    /* Every arm memcpys into a variable of the EXACT stored type, so the
     * sign/zero extension is an ordinary integer promotion and no
     * implementation-defined unsigned-to-signed conversion is involved. */
    switch (d) {
    case VELO_DTYPE_I64: {
        int64_t x;
        memcpy(&x, p + index * 8u, sizeof x);
        return x;
    }
    case VELO_DTYPE_I32: {
        int32_t x;
        memcpy(&x, p + index * 4u, sizeof x);
        return x;
    }
    case VELO_DTYPE_I16: {
        int16_t x;
        memcpy(&x, p + index * 2u, sizeof x);
        return x;
    }
    case VELO_DTYPE_I8: {
        int8_t x;
        memcpy(&x, p + index, sizeof x);
        return x;
    }
    case VELO_DTYPE_U8: {
        uint8_t x;
        memcpy(&x, p + index, sizeof x);
        return (int64_t)x;
    }
    case VELO_DTYPE_U16: {
        uint16_t x;
        memcpy(&x, p + index * 2u, sizeof x);
        return (int64_t)x;
    }
    default:
        return 0;
    }
}

/** @brief @p v reduced to what an element of integer format @p d holds: the
 * value a store followed by a load would give back (two's-complement wrap;
 * @p v unchanged for I64, a float or an invalid dtype). The one rule an
 * intermediate of a fused elementwise chain obeys, so a fused loop answers as
 * the unfused chain that stores every step. */
static inline int64_t
velo_dtype_wrap_i64(velo_dtype_t d, int64_t v)
{
    /* Through the unsigned type of the width, then its bytes read back as the
     * signed one: no out-of-range signed conversion, as the store does. */
    switch (d) {
    case VELO_DTYPE_I32: {
        uint32_t u = (uint32_t)v;
        int32_t s;
        memcpy(&s, &u, sizeof s);
        return (int64_t)s;
    }
    case VELO_DTYPE_I16: {
        uint16_t u = (uint16_t)v;
        int16_t s;
        memcpy(&s, &u, sizeof s);
        return (int64_t)s;
    }
    case VELO_DTYPE_I8: {
        uint8_t u = (uint8_t)v;
        int8_t s;
        memcpy(&s, &u, sizeof s);
        return (int64_t)s;
    }
    case VELO_DTYPE_U8:
        return (int64_t)(uint8_t)v;
    case VELO_DTYPE_U16:
        return (int64_t)(uint16_t)v;
    default:
        return v;
    }
}

/** @brief Write velo `int` @p v into element @p index, WRAPPING on overflow
 * (see the note above). A no-op for a float or invalid dtype. */
static inline void
velo_dtype_store_i64(void *base, velo_dtype_t d, size_t index, int64_t v)
{
    unsigned char *p = (unsigned char *)base;
    /* Narrowing runs through the UNSIGNED type of the target width, where the
     * reduction modulo 2^n is fully defined; the bytes written are the two's-
     * complement encoding either way. Going via the signed type instead would
     * lean on an implementation-defined conversion for out-of-range values. */
    switch (d) {
    case VELO_DTYPE_I64: {
        uint64_t u = (uint64_t)v;
        memcpy(p + index * 8u, &u, sizeof u);
        break;
    }
    case VELO_DTYPE_I32: {
        uint32_t u = (uint32_t)v;
        memcpy(p + index * 4u, &u, sizeof u);
        break;
    }
    case VELO_DTYPE_I16:
    case VELO_DTYPE_U16: {
        uint16_t u = (uint16_t)v;
        memcpy(p + index * 2u, &u, sizeof u);
        break;
    }
    case VELO_DTYPE_I8:
    case VELO_DTYPE_U8: {
        uint8_t u = (uint8_t)v;
        memcpy(p + index, &u, sizeof u);
        break;
    }
    default:
        break;
    }
}

#endif /* VELO_LANG_DTYPE_H */
