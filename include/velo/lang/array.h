/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file array.h
 * @brief domain.velo `Array[T]` storage blocks + the per-run object pool —
 *        THE FIRST UNBOXED CONTAINER IN THE VM.
 *
 * When it landed, every other heap compound in this layer stored tagged
 * values (they hold 8-byte slots, and no
 * bare value carries a tag at all). An `Array` never did. Its storage is a
 * flat, 64-byte-aligned block
 * of RAW elements in the declared `velo_dtype_t` — 4 bytes for an `F32`, 2 for
 * a `BF16`, 1 for a `U8` — and **no tag is stored anywhere**. An
 * `Array[F32, 1024]` is 4 KiB; the boxed list of the same 1024 floats is 16
 * KiB plus a tag test per element.
 *
 * That is the whole point of the phase, and it is why this header is worth
 * reading before the next unboxed container is written. Three properties make
 * it work, and a copy of this shape needs all three:
 *
 * 1. **THE ELEMENT TYPE IS STATIC, SO NO TAG IS NEEDED.** The checker knows
 *    every element of an `Array[F32]` is an F32; the runtime therefore never
 *    has to ask. A runtime tag would answer a question the type system
 *    already answered — the residue `docs/tensor-design.md`
 *    calls the boxing invariant's cousin. A container whose element type is
 *    not static cannot be de-boxed this way, and must not be de-boxed some
 *    other way.
 *
 * 2. **THE ACCESSOR IS SELECTED FROM `velo_dtype_class`, NOT CHOSEN BY A
 *    CALLER.** velo_lang_array_get/_set are the ONLY places the VM touches
 *    element storage, and each switches on the class exactly once. A
 *    float-class dtype therefore cannot reach `velo_dtype_load_i64`: there is
 *    no site at which the pair could be spelled wrongly. The C backend picks
 *    the same two accessors from the same class at emit time, and the
 *    checker's `a[i]` type comes from the same class again — one rule, three
 *    consumers, no cross-check needed because there is nothing to cross-check.
 *
 * 3. **BOXING HAPPENS AT THE BOUNDARY, ONCE, AND ONLY IN THE VM.** Reading an
 *    element hands back a BARE value whose kind is the dtype's
 *    (@ref velo_lang_array_elem_kind: float or int by class --
 *    the accessor carries no tag, the VM pushes by that kind), a per-ACCESS
 *    widening of a value that immediately becomes an operand, never a
 *    per-ELEMENT box in storage. The C backend has no such boundary and reads
 *    the raw element straight into a `double` / `int64_t`. Nothing here ever
 *    stores a `velo_lang_value_t`, and nothing added later may.
 *
 * LIFETIME follows the rest of the layer exactly (list.h is the model): the
 * object is owned by a per-run pool, `velo_lang_value_t` only borrows the
 * pointer, and the pool is freed once at the end of a run. Unlike a list, the
 * elements are not values, so there is nothing inside to walk on teardown —
 * one `free` for the block and one for the object.
 *
 * NOT CROSSING A TASK BOUNDARY, and it takes TWO mechanisms rather than one.
 * `array_fence` in typecheck_types_lookup.c is the DIAGNOSTIC: it refuses an
 * Array in every position from which a copy could be demanded, and each refusal
 * names the position. `lang_value_deepcopy`'s ARRAY arm (vm.c) is the
 * GUARANTEE: it refuses the copy itself.
 *
 * The fence alone was not enough, and the reason is worth carrying: it is a
 * whitelist of POSITIONS, and every one of its sites is an ANNOTATION or a
 * declared signature — so a container whose element type is INFERRED (a
 * `return [a]` from a task with no return annotation, and the tuple / dict /
 * comprehension variants) never reached it. Measured under ASan during review:
 * the child's pool freed the block under the parent, a heap-use-after-free.
 * The inference sites are fenced now too, but the copy-site refusal is the one
 * that is keyed on what actually happens rather than on enumerating the ways
 * to get there. See `docs/tensor-design.md` for the crossing slice.
 */
#ifndef VELO_LANG_ARRAY_H
#define VELO_LANG_ARRAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h> /* int64_t (a shape's extents and every index) */

#include "velo/lang/array_stats.h" /* velo_lang_array_stats_t */
#include "velo/lang/dtype.h"       /* velo_dtype_t + the block layout rules */
#include "velo/lang/fuse.h" /* velo_fuse_recipe_t — velo_lang_array_fused_eval */
/* velo_tensor_kern_t — the kernels' outcome. NOTE this is the OPPOSITE call
 * from `velo_ast_tensor_binop`'s, three files away, which returns a plain
 * `int` precisely to keep this header out of ast.h: ast.h is included by
 * fifteen files that have no business knowing what a kernel is, while array.h
 * is included only by the VM's own tensor path — which calls the kernels and
 * would have to include the leaf anyway. Different weight, different answer. */
#include "velo/lang/tensorkern.h"
#include "velo/lang/type.h" /* velo_lang_type_kind_t (a stored value's kind) */
#include "velo/lang/value.h"

struct velo_lang_list;      /* top_k's result (list.h) */
struct velo_lang_list_pool; /* where top_k mints it (list.h) */

/** A raw storage block of rank >= 1, or a ZERO-COPY VIEW of one. Mutable in
 * place; values borrow the pointer, so a write is visible through every alias
 * (the list's rule) — and, since T4, through every VIEW. */
struct velo_lang_array {
    /** The pool that minted this array — its ownership/lifetime domain. MUST
     * be first: the shared velo_lang_obj_header prefix (object.h). An Array
     * never crosses a task boundary in v1, so this is not (yet) read for a
     * copy-on-write decision the way a list's is; it is here because the
     * prefix is what lets any compound answer "who owns me" without a switch,
     * and an exception would break that. */
    const void *owner;
    /** The elements, @ref VELO_ARRAY_ALIGN-aligned. Raw storage in @c dtype
     * format — NEVER velo_lang_value_t. NULL only for the degraded object a
     * failed allocation yields (count is then 0, so no access reaches it).
     *
     * A VIEW BORROWS THIS POINTER from the array it was taken of, which is the
     * whole of what "zero-copy" means here. */
    unsigned char *data;
    /** The allocation @c data was carved out of, and the pointer that must be
     * freed. Held separately because the aligned base is an INTERIOR pointer:
     * C11's `aligned_alloc` is absent from MSVC's runtime (which spells it
     * `_aligned_malloc`, with a matching `_aligned_free`), so the portable
     * form is to over-allocate and align by hand — and then `free(data)` is
     * undefined behaviour.
     *
     * NULL FOR A VIEW, and that single fact is what makes the pool's teardown
     * correct without a refcount: every object is freed exactly once, and only
     * the one that allocated a block frees it. Both live in the same run-long
     * pool, so a view can never outlive its base. */
    void *block;
    size_t count; /**< elements THIS view spans, not bytes. */
    velo_dtype_t dtype;
    uint8_t ndim; /**< 1..VELO_TENSOR_MAX_RANK. */
    /** SENSITIVE (a secret key's bytes, DEC-SODIUM-5): the pool zeroes the
     *  block with velo_secure_zero before it frees it, a view of it is
     *  sensitive too and @ref velo_lang_array_copy carries the mark. Set
     *  only by @ref velo_lang_array_new_sensitive. */
    bool sensitive;
    /** MOVE-ONLY (@ref velo_lang_array_mark_move_only): a copy takes the
     *  bytes and zeroes this array. */
    bool move_only;
    /** Elements from @c data to element (0, 0, …) of this view. Non-zero only
     * for a slice. */
    int64_t offset;
    int64_t shape[VELO_TENSOR_MAX_RANK];
    /** Per-axis stride in ELEMENTS (never bytes — the accessors in dtype.h are
     * indexed in elements, and a byte stride would stop being expressible the
     * day a sub-byte format lands). Row-major for a freshly allocated block;
     * permuted by transpose, and left alone by reshape and slice. */
    int64_t strides[VELO_TENSOR_MAX_RANK];
};

/** Owns every array created during one evaluation/execution run. */
typedef struct velo_lang_array_pool {
    struct velo_lang_array **items;
    size_t count;
    size_t cap;
} velo_lang_array_pool_t;

/**
 * @brief Allocates a ZERO-FILLED, row-major array of shape @p shape (@p ndim
 *        axes) in format @p d, owned by @p pool.
 *
 * Zero-filled rather than uninitialised, and it is a semantic choice, not
 * hygiene: `Array[F32, 8]()` must mean the same block on both backends, and
 * "whatever the allocator handed back" is not the same block twice. All-zero
 * bytes are +0.0 in every float format here and 0 in every integer one, so the
 * fill is one `memset` and needs no per-dtype arm.
 *
 * @return NULL when @p shape is not a legal shape for @p d
 *         (velo_tensor_elems / velo_array_bytes answer 0) or on allocation
 *         failure. The caller raises the fault; this reports by return value
 *         only.
 */
struct velo_lang_array *velo_lang_array_new(velo_lang_array_pool_t *pool,
                                            velo_dtype_t d,
                                            const int64_t *shape, uint8_t ndim);

/**
 * @brief @ref velo_lang_array_new marked SENSITIVE (the `sodium` module's
 *        key bytes): the pool zeroes it with velo_secure_zero when it frees
 *        it (velo_lang_array_pool_rewind / _free). The VM twin of
 *        velo_arena_alloc_sensitive. NULL as velo_lang_array_new.
 */
struct velo_lang_array *
velo_lang_array_new_sensitive(velo_lang_array_pool_t *pool, velo_dtype_t d,
                              const int64_t *shape, uint8_t ndim);

/**
 * @brief Make @p a MOVE-ONLY (a `sodium` stream's state, which must live in
 *        one place): @ref velo_lang_array_copy then hands its bytes to the
 *        copy and zeroes @p a, so two live copies never exist, whatever
 *        route made the copy. The twin of velo_cgarray_mark_move_only.
 */
void velo_lang_array_mark_move_only(struct velo_lang_array *a);

/**
 * @brief DEEP-COPY @p src into @p pool — the VM half of an `Array`/`Tensor`
 *        crossing a task boundary (the T3 crossing fence).
 *
 * The copy is a fresh COMPACT, row-major, offset-0 base of @p src's shape and
 * dtype, filled through @ref velo_tensor_pack — dtype.h's ONE materialization
 * rule, which the emitted C's `velo_cgarray_copy` calls too, so the two
 * backends cannot disagree about a crossed tensor's contents. A VIEW is
 * therefore MATERIALIZED, not aliased: a view borrows a block owned by the
 * pool that is about to die, which is the whole reason a crossing needs a copy
 * at all.
 *
 * The result is owned by @p pool like every other array, so it is freed once
 * at that pool's teardown; the caller stores the pointer in a value and
 * nothing else.
 *
 * A MOVE-ONLY source (@ref velo_lang_array_mark_move_only) is zeroed: the
 * copy is a move, the one write through @p src.
 *
 * @return NULL on allocation failure (the caller raises); never a partial
 *         copy.
 */
struct velo_lang_array *velo_lang_array_copy(velo_lang_array_pool_t *pool,
                                             const struct velo_lang_array *src);

/**
 * @brief Reads the element at multi-index @p idx (@p n components), WIDENED to
 *        velo's compute scalar — a `float` value for a float-class dtype, an
 *        `int` value for an integer one.
 *
 * The accessor is selected from @ref velo_dtype_class; see property (2) at the
 * top of this file. Bounds and negative-index normalisation are
 * `velo_tensor_offset`'s, which the C backend's accessor calls too.
 *
 * @return false when @p n is not the rank or a component is out of range (the
 *         caller raises the positioned fault — it has to be the VM's, since
 *         only the VM knows the current instruction's position); @p out is
 *         then untouched.
 */
bool velo_lang_array_get(const struct velo_lang_array *a, const int64_t *idx,
                         uint8_t n, velo_lang_value_t *out);

/** @brief The static kind of @p a's widened elements -- what
 *  @ref velo_lang_array_get and @ref velo_lang_array_sum hand back:
 * VELO_LT_FLOAT for a float-class dtype, VELO_LT_INT for an integer one (and,
 * unreachable, a classless dtype). The one place the class becomes a value
 * kind. */
velo_lang_type_kind_t
velo_lang_array_elem_kind(const struct velo_lang_array *a);

/** Why a store did not happen — the ONE outcome vocabulary
 * velo_lang_array_set answers in.
 *
 * AN ENUM RATHER THAN THE OLD `bool`, because the two refusals want DIFFERENT
 * error codes and different messages, and a caller that could keep reading the
 * result as "did it work" would silently report a trapped NaN as an index
 * violation. There are two call sites (the INDEX and TENSOR_INDEX opcodes) and
 * one reader of this enum between them — @c array_store_report in vm.c. */
typedef enum velo_lang_array_store_t {
    VELO_LANG_ARRAY_STORE_OK = 0,
    VELO_LANG_ARRAY_STORE_RANGE, /**< @p n is not the rank, or a component is
                                      out of range; nothing was written. */
    VELO_LANG_ARRAY_STORE_NAN,   /**< The numerical guard is armed and the value
                                      is a NaN; nothing was written. */
    VELO_LANG_ARRAY_STORE_INF    /**< Ditto for +Inf / -Inf. */
} velo_lang_array_store_t;

/**
 * @brief Writes @p v at multi-index @p idx, NARROWED to the storage format
 *        (float: round to nearest, ties to even; integer: two's-complement
 *        wrap — dtype.h's contract, shared with the C backend).
 *
 * Same class selection and same bounds rule as velo_lang_array_get. The float
 * arm is additionally the VM's ONE numerical-guard site (velo/lang/trap.h): an
 * armed guard refuses a non-finite value and writes nothing, and the caller
 * raises the positioned fault, exactly as it does for a range violation.
 *
 * @return VELO_LANG_ARRAY_STORE_OK, or which refusal applied — the caller owns
 *         reporting. NOTE the return is an ERROR CODE, not a success flag:
 *         OK is 0, so `if (!velo_lang_array_set(...))` means the OPPOSITE of
 *         what the old bool spelling meant — always compare against the enum.
 *         the fault because only the VM knows the current position.
 *
 * @p vk is @p v's STATIC kind as the compiler pushed it: it,
 * not @p v's runtime tag, says which payload field holds the number --
 * VELO_LT_FLOAT reads `.as.f`, VELO_LT_BOOL `.as.b`, every other (int-like)
 * kind `.as.i`. The checker admits only those three classes here.
 */
velo_lang_array_store_t velo_lang_array_set(struct velo_lang_array *a,
                                            const int64_t *idx, uint8_t n,
                                            velo_lang_value_t v,
                                            velo_lang_type_kind_t vk);

/**
 * @brief A ZERO-COPY view of @p a with shape @p shape — `t.reshape[2, 3]()`.
 *
 * THE VIEW ALIASES @p a's BLOCK; nothing is copied and nothing is owned. The
 * element count must agree (the checker proves it statically, so a
 * disagreement here can only be a compiler bug) and @p a must be CONTIGUOUS,
 * which only a transposed view is not — that is the one thing about a reshape
 * the type system cannot say, so it is the DEC-4-FAULT-SEAM half.
 *
 * @return NULL on a violation or allocation failure.
 */
struct velo_lang_array *velo_lang_array_reshape(velo_lang_array_pool_t *pool,
                                                const struct velo_lang_array *a,
                                                const int64_t *shape,
                                                uint8_t ndim);

/** @brief A ZERO-COPY view of @p a with every axis reversed —
 *         `t.transpose()`. Total: any rank transposes, rank 1 to itself. */
struct velo_lang_array *
velo_lang_array_transpose(velo_lang_array_pool_t *pool,
                          const struct velo_lang_array *a);

/**
 * @brief A ZERO-COPY, rank-preserving view of the half-open range
 *        [@p lo, @p hi) on axis 0, strided by @p step — `t.slice[1, 3]()`
 *        (@p step 1) or `t.slice[1, 9, 2]()`.
 *
 * @p step is always positive here: the checker folds it at compile time and
 * refuses zero or negative there (a negative tensor slice step is DEFERRED,
 * DEC-65-2), so this is a defensive re-check of a property a compiling
 * program can never violate — the same posture @ref velo_tensor_slice_ok
 * already documents for @p lo / @p hi.
 *
 * @return NULL when the range is not a non-empty sub-range of axis 0, @p step
 *         is not positive, or on allocation failure.
 */
struct velo_lang_array *velo_lang_array_slice(velo_lang_array_pool_t *pool,
                                              const struct velo_lang_array *a,
                                              int64_t lo, int64_t hi,
                                              int64_t step);

/**
 * @brief A ZERO-COPY, RANK-REDUCING view of @p a — `t[i]` at a RUN-TIME index
 *        (classifier slice C6).
 *
 * @p n indices (@p n < @c a->ndim) name a position on the LEADING axes; the
 * result is a view of rank `a->ndim - n` over the axes that remain, at the
 * offset those indices select. `t[i]` on a rank-2 tensor is therefore row `i`
 * as a rank-1 view, `len()` of which is the base's axis 1 — which is how the
 * classifier dream reads a non-zero extent (`len(x[0])`).
 *
 * THE INDEX RULE IS THE ELEMENT ACCESS'S, BECAUSE IT IS LITERALLY THE SAME
 * FUNCTION: @ref velo_tensor_offset over the first @p n axes. So a negative
 * index counts from the end of its own axis, an out-of-range one is refused on
 * the same axis with the same bound, and `x[i][j]` can never be in range where
 * `x[i, j]` is not. The emitted C's @c velo_cgarray_row calls it too.
 *
 * @return NULL when @p n is not 1..@c a->ndim-1, when any index is out of
 *         range on its axis, or on allocation failure. The caller raises the
 *         fault; this reports by return value only.
 */
struct velo_lang_array *velo_lang_array_row(velo_lang_array_pool_t *pool,
                                            const struct velo_lang_array *a,
                                            const int64_t *idx, uint8_t n);

/* --- THE COMPUTE KERNELS ---------------------------------- *
 *
 * The VM's half of `a + b`, `a.matmul(b)`, `t.relu()` and `t.sum()`. Each one
 * builds a borrowed @c velo_tensor_ref_t, mints its result in @p pool and
 * calls the SHARED CORE in `velo/lang/tensorkern.h` — the same C the emitted
 * program runs, which is what makes a wrong answer impossible to have on only
 * one backend (and, per that header, is also why parity alone cannot pin them:
 * every kernel needs an independent expectation).
 *
 * ALL THREE ALLOCATING ONES REPORT THE SAME TWO WAYS, because a caller has to
 * tell the failures apart: NULL is an ALLOCATION failure (the VM raises
 * VELO_ERROR_OUT_OF_MEMORY), and a non-OK @p st on a non-NULL result is the
 * kernel's own refusal — a trapped non-finite element (which the caller turns
 * into a positioned VELO_ERROR_TRAP_NUMERIC, exactly as a refused element
 * store is) or the unreachable shape disagreement.
 */

/** @brief `a <op> b` elementwise into a NEW array, @p op a
 * @c velo_tensor_op_t. @p a and @p b must already agree (the checker proved
 * it, except for two DYNAMIC rank-1 lengths — the one disagreement that
 * reaches @p st). */
struct velo_lang_array *velo_lang_array_binop(velo_lang_array_pool_t *pool,
                                              int op,
                                              const struct velo_lang_array *a,
                                              const struct velo_lang_array *b,
                                              velo_tensor_kern_t *st);

/** @brief `a <op> s` (or `s <op> a` when @p s_right is false) elementwise into
 * a NEW array of @p a's own type — the BROADCAST half.
 *
 * @p sv carries the scalar in whichever field @p a's storage class reads: the
 * float kernel takes `sv.as.f` and the integer one `sv.as.i`, and the COMPILER
 * has already widened an int scalar in a float chain (a trailing
 * `VELO_OP_I2F`), so this never consults the value's tag. Reports exactly like
 * @ref velo_lang_array_binop, with one more refusal reachable: a zero divisor
 * (`VELO_TENSOR_KERN_DIVZERO`). */
struct velo_lang_array *velo_lang_array_binop_scalar(
    velo_lang_array_pool_t *pool, int op, const struct velo_lang_array *a,
    velo_lang_value_t sv, bool s_right, velo_tensor_kern_t *st);

/** @brief `relu(a)` elementwise into a NEW array of @p a's own type. */
struct velo_lang_array *velo_lang_array_relu(velo_lang_array_pool_t *pool,
                                             const struct velo_lang_array *a,
                                             velo_tensor_kern_t *st);

/** @brief `abs(a)` elementwise into a NEW array of @p a's own type. */
struct velo_lang_array *velo_lang_array_abs(velo_lang_array_pool_t *pool,
                                            const struct velo_lang_array *a,
                                            velo_tensor_kern_t *st);

/** @brief `<unaryfn>(a)` elementwise into a NEW array of @p a's own (FLOAT-
 * CLASS ONLY) type — the FOUR transcendental kernels (classifier
 * C4): `exp`/`log`/`sigmoid`/`tanh`, told apart by @p op (a
 * `velo_tensor_unary_op_t`, tensorkern.h). ONE function for all four, the
 * same economy `velo_lang_array_binop`'s own `op` parameter takes for
 * `+ - * /`, rather than four near-identical entry points. */
struct velo_lang_array *velo_lang_array_unaryfn(velo_lang_array_pool_t *pool,
                                                int op,
                                                const struct velo_lang_array *a,
                                                velo_tensor_kern_t *st);

/** @brief The rank-2 matrix product into a NEW `[a rows, b columns]` array.
 *
 * @p may_delegate is the surface name the program wrote, forwarded to the one
 * kernel: false for `a.matmul(b)` (the T5 contract, exact) and true for
 * `a.matmul_accel(b)` (T6-3, which may reassociate the reduction). It is a
 * parameter rather than two entry points for the same reason `tensorkern.h`
 * has one kernel — see @ref velo_tensor_matmul. */
struct velo_lang_array *velo_lang_array_matmul(velo_lang_array_pool_t *pool,
                                               const struct velo_lang_array *a,
                                               const struct velo_lang_array *b,
                                               bool may_delegate,
                                               velo_tensor_kern_t *st);

/** @brief The sum of every element, in the row-major logical order
 * `tensorkern.h` specifies — a `float` value for a float-format @p a and an
 * `int` value for an integer one. Allocates nothing and cannot fail. */
velo_lang_value_t velo_lang_array_sum(const struct velo_lang_array *a);

/** @brief `t.mean()` — `sum()/count`, ONE division, as a `float` (classifier
 * C5). FLOAT-CLASS ONLY (the checker refuses an integer-format receiver,
 * `check_tensor_kernel`); allocates nothing and cannot fail. */
velo_lang_value_t velo_lang_array_mean(const struct velo_lang_array *a);

/**
 * @brief `t.sum(axis=k)` / `t.mean(axis=k)` on a RANK-2 @p a, into a NEW
 *        rank-1 array of @p a's own format (classifier C5).
 *
 * @p axis is 0 or 1; a literal out of range is a compile error
 * (`check_tensor_kernel`) and never reaches here, but a RUN-TIME `axis=`
 * expression can, so an out-of-range value here is the reachable
 * @ref VELO_TENSOR_KERN_SHAPE fault. @p want_mean divides the reduced axis's
 * accumulator by its extent once, before the single narrowing store —
 * FLOAT-CLASS ONLY when true, the checker's own refusal. Reports exactly like
 * the other allocating kernels: NULL is an allocation failure, a non-OK
 * @p st on a live result is the kernel's own refusal.
 */
struct velo_lang_array *
velo_lang_array_reduce_axis(velo_lang_array_pool_t *pool,
                            const struct velo_lang_array *a, int64_t axis,
                            bool want_mean, velo_tensor_kern_t *st);

/**
 * @brief `t.softmax(axis=k, causal=c)`: a NEW array of @p a's shape and
 *        format (tensorkern_nn.h's velo_tensor_softmax). Reports like the
 *        other allocating kernels: NULL is an allocation failure, a non-OK
 *        @p st on a live result the kernel's own refusal (a run-time axis out
 *        of range, or a causal mask on more rows than columns).
 */
struct velo_lang_array *velo_lang_array_softmax(velo_lang_array_pool_t *pool,
                                                const struct velo_lang_array *a,
                                                int64_t axis, bool causal,
                                                velo_tensor_kern_t *st);

/**
 * @brief `t.take(ids)`: a NEW array of @p a's format holding the elements
 *        (rank 1) or rows (rank 2) at the @p n @p ids, in order
 *        (tensorkern_nn.h's velo_tensor_take). An id out of range is the
 *        kernel's VELO_TENSOR_KERN_INDEX.
 */
struct velo_lang_array *velo_lang_array_take(velo_lang_array_pool_t *pool,
                                             const struct velo_lang_array *a,
                                             const int64_t *ids, int64_t n,
                                             velo_tensor_kern_t *st);

/**
 * @brief `t.max()` (@p want_argmax false: the receiver's class) /
 *        `t.argmax()` (an int position). @p st is VELO_TENSOR_KERN_EMPTY for
 *        a tensor with no element (the value is then 0).
 */
velo_lang_value_t velo_lang_array_max(const struct velo_lang_array *a,
                                      bool want_argmax, velo_tensor_kern_t *st);

/**
 * @brief `t.top_k(k)`: a NEW List[int] in @p pool of the k largest
 *        elements' positions, largest first (tensorkern_nn.h's
 *        velo_tensor_top_k). NULL with @p st OK is an allocation failure;
 *        a k out of range is VELO_TENSOR_KERN_K_RANGE.
 */
struct velo_lang_list *velo_lang_array_top_k(struct velo_lang_list_pool *pool,
                                             const struct velo_lang_array *a,
                                             int64_t k, velo_tensor_kern_t *st);

/**
 * @brief `t.normalize(eps=e)`: a NEW array, each lane along the last axis
 *        divided by its L2 norm, at least @p eps.
 */
struct velo_lang_array *
velo_lang_array_normalize(velo_lang_array_pool_t *pool,
                          const struct velo_lang_array *a, double eps,
                          velo_tensor_kern_t *st);

/**
 * @brief `t.layer_norm(g, b, eps=e)` (@p b non-NULL) / `t.rms_norm(g, eps=e)`
 *        (@p b NULL): a NEW array of @p a's shape and format
 *        (tensorkern_nn.h's velo_tensor_norm). Reports like the other
 *        allocating kernels; a scale or shift whose length is not the last
 *        axis's is the kernel's shape refusal.
 */
struct velo_lang_array *velo_lang_array_norm(velo_lang_array_pool_t *pool,
                                             const struct velo_lang_array *a,
                                             const struct velo_lang_array *g,
                                             const struct velo_lang_array *b,
                                             double eps,
                                             velo_tensor_kern_t *st);

/**
 * @brief Is @p a laid out so that logical position `k` is at element offset
 *        `off + k`? The VM's twin of `velo_cgtensor_flat` (cgarray.h) —
 *        the fused-chain compile's (compiler.c) run-time precondition, see
 *        @ref velo_lang_array_fused_eval.
 */
bool velo_lang_array_flat(const struct velo_lang_array *a);

/** @brief Is @p b flat AND the same shape as @p a — the per-operand half of
 * the fusion condition, mirroring `velo_cgtensor_fuse_ok` exactly (no dtype
 * check: the checker already proves agreement, and this must decide the SAME
 * way native's own runtime test does for the same state). */
bool velo_lang_array_fuse_ok(const struct velo_lang_array *a,
                             const struct velo_lang_array *b);

/**
 * @brief `out = <fused chain>` — the VM's twin of the C backend's automatic
 *        elementwise fusion, evaluating @p recipe's postfix
 *        program over @p leaves in ONE pass: every intermediate is a
 *        `double` (or wrapping `int64_t`) held on a small evaluation stack,
 *        narrowed to the storage format exactly ONCE, at the final store —
 *        never materialised as its own array and re-narrowed, which is the
 *        rounding divergence this exists to close (fuse.h has the full
 *        argument).
 *
 * @p leaves must already satisfy @ref velo_lang_array_flat /
 * @ref velo_lang_array_fuse_ok pairwise (the caller — VELO_OP_TENSOR_FUSE_TEST
 * — has just proved it); this function does not re-check shape or
 * contiguity, only walks. The result takes @p leaves[0]'s shape and
 * @p recipe's dtype.
 *
 * @p scalars holds the chain's BROADCAST operands, `recipe->
 * nscalars` of them in the compiler's own collection order, each read from the
 * field @p recipe's class selects — the same already-widened values the
 * `VELO_FUSE_STEP_SCALAR` steps index.
 *
 * Reports exactly like the other allocating kernels (array.h's own doc above
 * this comment): NULL with `*st == VELO_TENSOR_KERN_OK` is an allocation
 * failure; a non-OK @p st on a non-NULL result is the numerical guard's own
 * refusal (unreachable in practice — the caller only takes this path while
 * the guard is DISARMED, VELO_OP_TENSOR_FUSE_TEST's own precondition — kept
 * here anyway so this function's contract does not silently depend on its
 * one caller's care).
 */
struct velo_lang_array *velo_lang_array_fused_eval(
    velo_lang_array_pool_t *pool, const velo_fuse_recipe_t *recipe,
    struct velo_lang_array *const *leaves, size_t nleaves,
    const velo_lang_value_t *scalars, size_t nscalars, velo_tensor_kern_t *st);

/* --- ONE DESCRIPTION OF AN ARRAY ------------------- *
 *
 * The debug REPL's `inspect <name>` (DEC-D2-STATS (a)) — and, when it lands,
 * an `Array.min()`. It is HERE and not in `vmdebug.c` because it is an
 * operation on the type: a debugger that walked the storage itself would be a
 * second copy of the odometer, keyed on a different axis from this one, which
 * is the shape this project pays for most.
 *
 * NOT A `tensorkern.h` KERNEL, and the line is worth stating because `sum` IS
 * one. That header holds the C the EMITTED PROGRAM runs — the split exists so
 * a wrong answer cannot exist on only one backend — and no emitted program
 * computes this: the debugger reads a VM task's `velo_lang_array` objects, on
 * either backend, through the one `velo_debuglang_*` core. The day
 * `Array.min()` gives the emitter something to lower, the loop below moves
 * into tensorkern.h and this wraps it exactly as velo_lang_array_sum does.
 */

/**
 * @brief Describe @p a and reduce it in ONE strided pass — no allocation, no
 *        park, O(count).
 *
 * THE WALK IS THE ODOMETER, NEVER A FLAT SCAN, and that is the whole of what
 * makes it correct for a VIEW: `data` is borrowed, `offset` is where logical
 * element (0, 0, …) starts and `strides` may be permuted, so
 * `data[0 .. count-1]` is a different element SET from the view's for anything
 * but a base block. It walks through @ref velo_tensor_lin — the one index rule
 * every kernel and the emitted C already share — so there is no second
 * spelling to get wrong.
 *
 * TOTAL. @p a may be NULL and its @c data may be NULL (the degraded object a
 * failed allocation yields); @p out is then a zero count with NaN statistics,
 * never untouched. @p out must not be NULL.
 */
void velo_lang_array_stats(const struct velo_lang_array *a,
                           velo_lang_array_stats_t *out);

/**
 * @brief Frees every array in @p pool (block and object) and the pool's own
 *        array, then resets it. NULL-safe.
 */
void velo_lang_array_pool_free(velo_lang_array_pool_t *pool);

/**
 * @brief Free every array (block and object) minted at or after @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; @c cap and
 *        the pool's own array are KEPT. NULL-safe; a no-op when
 *        `mark >= count`.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing.
 * A VIEW minted past the mark over a base minted before it is freed
 * alone (a view borrows its base's block); a view can never predate its
 * base, so the reverse cannot arise.
 */
void velo_lang_array_pool_rewind(velo_lang_array_pool_t *pool, size_t mark);

#endif /* VELO_LANG_ARRAY_H */
