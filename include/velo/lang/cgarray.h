/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgarray.h
 * @brief The generated code's `Array[T]` storage block.
 *
 * The native twin of `velo/lang/array.h`, and — like every other `cg*.h` —
 * fixed, program-independent, `static inline`, INCLUDED by the emitted C
 * rather than expanded into it. cgfile.h / cgsock.h / cgchan.h are the model.
 *
 * WHAT IS DIFFERENT FROM EVERY OTHER CONTAINER HERE. `velo_list_i64` (cgobj.h)
 * stores one `int64_t` SLOT per element and punts a double through a union;
 * a `velo_cgarray` stores the element in its declared `velo_dtype_t` format,
 * so an `Array[F32, 1024]` is 4096 bytes rather than 8192, and a `BF16` one is
 * 2048. There is no slot, no pun and no tag.
 *
 * TWO THINGS THE STRUCT DELIBERATELY DOES NOT CARRY:
 *
 * - **The dtype.** It is a compile-time constant the emitter passes to every
 *   accessor below, which is what lets the C compiler fold
 *   `velo_dtype_load_f64`'s switch down to the one `memcpy` for that format.
 *   Storing it would be storing something the type system already knows —
 *   the same mistake as a per-element tag, one level up.
 * - **An owner.** The VM's object carries its minting pool because the VM's
 *   values are copy-on-written across a task boundary. Natively the storage is
 *   arena memory reclaimed with the task, and a value that CROSSES one (gitea
 *   a struct field, a spawn argument, a spawned result) is DEEP-COPIED
 *   into the destination's arena by `velo_cgarray_copy` below — so the copy
 *   belongs to whatever arena minted it and still needs no owner field to say
 *   so.
 *
 * THE ACCESSORS COME IN TWO FAMILIES — `_f64` and `_i64` — and the EMITTER
 * picks between them from `velo_dtype_class(d)` at one site, exactly as
 * `velo_lang_array_get`/`_set` switch on the same class at one site in the VM
 * and as the checker types `a[i]` from it. A float-class dtype therefore
 * cannot reach an integer accessor: there is no place the pair is spelled
 * independently, so the mismatch is unrepresentable rather than checked.
 *
 * BOUNDS ARE CHECKED IN THE ACCESSOR, not by a separate index helper, and that
 * is not a style choice: a helper that returned a validated index would have
 * to return SOMETHING on a violation, and every value it could return is a
 * legal offset into a block whose base may be NULL (the OOM object below). The
 * check and the access are one operation here for the same reason
 * `velo_cglist_i64_get` is one operation in cgobj.h — a violation latches the
 * error word first-wins and yields a safe zero, and the emitted statement's
 * fault edge then ends the task at the right line (the T2b site latch).
 */
#ifndef VELO_LANG_CGARRAY_H
#define VELO_LANG_CGARRAY_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/bytesconv.h" /* to_le_bytes / from_le_bytes */
#include "velo/lang/cgkeyed.h"   /* velo_list_i64 (take's ids) */
#include "velo/lang/cgobj.h"     /* velo_cgalloc(_aligned), seen map, dict_ii */
#include "velo/lang/cgrt.h" /* velo_cgfault + velo_cgfault_code + velo_cgmsgf */
#include "velo/lang/dtype.h"    /* the conversions + the block layout rules */
#include "velo/lang/faultmsg.h" /* velo_lang_fault_kind_t (velo_cgfault_kind) */
#include "velo/lang/tensorkern.h" /* the ONE compute core (kernels + fusion) */
#include "velo/lang/tensorkern_nn.h" /* the neural-network kernels */
#include "velo/lang/trap.h" /* velo_lang_trap_check — the numerical guard */
#include "velo/types.h"     /* velo_error_code_t */

/** A raw storage block of rank >= 1, or a ZERO-COPY VIEW of one.
 *
 * ONE STRUCT FOR BOTH, and one for `Array` and `Tensor` alike, because they are
 * one type: `Array[F32, 8]` is `Tensor[F32, [8]]` with ndim 1, row-major
 * strides {1} and offset 0. A view differs only in what its shape, strides and
 * offset say about the SAME `velo__data`. Nothing here records whether an
 * object is a base or a view — natively there is nothing to own (the block is
 * arena memory reclaimed with the task), so the distinction has no consumer. */
typedef struct velo_cgarray {
    unsigned char *velo__data; /**< VELO_ARRAY_ALIGN-aligned raw elements. */
    int64_t velo__off;         /**< elements from velo__data to element 0. */
    int64_t velo__count;       /**< elements THIS view spans, not bytes. */
    int64_t velo__ndim;
    int64_t velo__shape[VELO_TENSOR_MAX_RANK];
    int64_t velo__strides[VELO_TENSOR_MAX_RANK]; /**< in ELEMENTS. */
    /** Nonzero for SENSITIVE bytes (a secret key's, DEC-SODIUM-5): the block
     *  is a span of velo_arena_alloc_sensitive, which the arena zeroes when
     *  it gives the bytes back. A view copies it with the descriptor, and
     *  velo_cgarray_copy mints a sensitive block for it. The bit
     *  VELO_CGARRAY_MOVE_ONLY on top makes a copy a MOVE. */
    int64_t velo__sensitive;
} velo_cgarray;

/** velo__sensitive's MOVE-ONLY bit (velo_cgarray_mark_move_only). */
#define VELO_CGARRAY_MOVE_ONLY 2

/** Make @p velo__a MOVE-ONLY (a `sodium` stream's state, which must live in
 *  one place): velo_cgarray_copy then hands its bytes to the copy and
 *  zeroes the source, so two live copies never exist, whatever route made
 *  the copy. The VM's velo_lang_array_mark_move_only. */
static inline void
velo_cgarray_mark_move_only(velo_cgarray *velo__a)
{
    velo__a->velo__sensitive |= VELO_CGARRAY_MOVE_ONLY;
}

/** The OOM / bad-shape object — cgobj.h's `velo_cg_oom_list` discipline: an
 * empty, never-written singleton, so a failed allocation cannot propagate a
 * NULL into the next helper of the same statement. Every accessor below is
 * bounds-checked, and a zero extent on axis 0 fails every bound, so the NULL
 * `data` is unreachable through them. To every kernel it is indistinguishable
 * from a legal empty array, which is sound because it is reached only after a
 * latched fault or as a never-read zero placeholder. (Rank 1 rather than 0 so
 * that `velo__shape[0]` — which is what `len()` emits — is always a real read.)
 */
static velo_cgarray velo_cg_oom_array = {
    (unsigned char *)0, 0, 0, 1, {0}, {1}, 0};

/** The block of a sensitive array: velo_cgalloc_aligned's latch and unbound
 *  arm over velo_arena_alloc_sensitive. */
static inline void *
velo_cgalloc_sensitive(velo_arena_t *velo__arena, size_t velo__n)
{
    void *velo__p = velo_arena_alloc_sensitive(velo__arena, velo__n,
                                               (size_t)VELO_ARRAY_ALIGN);
    if (velo__p == NULL &&
        !velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) {
        velo_cgalloc_die();
    }
    return velo__p;
}

/**
 * `Array[<dt>](n)` / `Array[<dt>, N]()` / `Tensor[<dt>, [...]]()` — a
 * ZERO-FILLED block, row-major.
 *
 * The shape rule is `velo_tensor_elems` + `velo_array_bytes`, which are
 * dtype.h's ONE copy and are also what the VM's `velo_lang_array_new` calls —
 * so a shape that faults here faults there, and the checker's compile-time
 * refusal of a static shape outside the same bound is the third reader of the
 * same constants.
 *
 * The body is velo_cgarray__mint, which a SENSITIVE block shares
 * (velo_cgarray_new_sensitive).
 */
static inline velo_cgarray *
velo_cgarray__mint(velo_arena_t *velo__arena, int32_t velo__dt,
                   const int64_t *velo__shape, int64_t velo__nd,
                   velo_error_code_t *velo__err, int64_t velo__sens)
{
    int64_t velo__n = velo_tensor_elems(velo__shape, (uint8_t)velo__nd);
    size_t velo__b = velo_array_bytes((velo_dtype_t)velo__dt, velo__n);
    if (velo__b == 0) {
        /* A shape outside 0..VELO_ARRAY_MAX_LEN: the VM's wording,
         * naming the offending axis (or the product when each axis is fine). */
        if (*velo__err == VELO_SUCCESS) {
            *velo__err = VELO_ERROR_LANG_RUNTIME;
            int64_t velo__bad = 0;
            bool velo__per_axis = false;
            for (int64_t velo__k = 0; velo__k < velo__nd; velo__k++) {
                if (velo__shape[velo__k] < 0 ||
                    velo__shape[velo__k] > VELO_ARRAY_MAX_LEN) {
                    velo__bad = velo__shape[velo__k];
                    velo__per_axis = true;
                    break;
                }
            }
            if (velo__per_axis) {
                velo_cgmsgf(VELO_LANG_FAULT_ARRAY_LEN_FMT,
                            (long long)VELO_ARRAY_MAX_LEN,
                            (long long)velo__bad);
            } else {
                velo_cgmsgf(VELO_LANG_FAULT_TENSOR_TOTAL_FMT,
                            (long long)VELO_ARRAY_MAX_LEN);
            }
        }
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__a = velo_cgalloc(velo__arena, sizeof *velo__a);
    if (velo__a == NULL) {
        return &velo_cg_oom_array;
    }
    velo__a->velo__data = velo__sens != 0
                              ? velo_cgalloc_sensitive(velo__arena, velo__b)
                              : velo_cgalloc_aligned(velo__arena, velo__b,
                                                     (size_t)VELO_ARRAY_ALIGN);
    if (velo__a->velo__data == NULL) {
        return &velo_cg_oom_array;
    }
    memset(velo__a->velo__data, 0, velo__b);
    velo__a->velo__off = 0;
    velo__a->velo__count = velo__n;
    velo__a->velo__ndim = velo__nd;
    for (int64_t velo__i = 0; velo__i < velo__nd; velo__i++) {
        velo__a->velo__shape[velo__i] = velo__shape[velo__i];
    }
    velo_tensor_row_major_strides(velo__a->velo__shape, (uint8_t)velo__nd,
                                  velo__a->velo__strides);
    velo__a->velo__sensitive = velo__sens;
    return velo__a;
}

static inline velo_cgarray *
velo_cgarray_new(velo_arena_t *velo__arena, int32_t velo__dt,
                 const int64_t *velo__shape, int64_t velo__nd,
                 velo_error_code_t *velo__err)
{
    return velo_cgarray__mint(velo__arena, velo__dt, velo__shape, velo__nd,
                              velo__err, 0);
}

/** velo_cgarray_new for SENSITIVE bytes (the `sodium` module's keys): the
 *  block is a span the arena zeroes when it gives it back
 *  (velo_arena_alloc_sensitive), the VM's velo_lang_array_new_sensitive. */
static inline velo_cgarray *
velo_cgarray_new_sensitive(velo_arena_t *velo__arena, int32_t velo__dt,
                           const int64_t *velo__shape, int64_t velo__nd,
                           velo_error_code_t *velo__err)
{
    return velo_cgarray__mint(velo__arena, velo__dt, velo__shape, velo__nd,
                              velo__err, 1);
}

/**
 * DEEP-COPY @p velo__src into @p velo__arena — THE ONE ARRAY/TENSOR CROSSING
 * COPY on the native side (the T3 crossing fence).
 *
 * EVERY position an `Array`/`Tensor` crosses a task boundary at calls THIS
 * function, and the list is the point of naming it rather than inlining the
 * five lines at each. FIVE SITES, and the list is exhaustive as written —
 * a reader-list that names a site which does not exist is worse than none,
 * because it is the declared anchor of the gate/emitter pairing:
 *
 *   1. a STRUCT FIELD — inside the generated `velo_cguser_<S>___I___copy`
 *      (`emit_native_struct_copy_fields`, codegen.c);
 *   2. a SPAWN ARGUMENT — the owner-side region snapshot
 *      (`emit_native_spawn_arg`, codegen_async_spawn.c);
 *   3. a SPAWN/AWAIT RESULT, including a `select` capture of the same future
 *      — the child's `lower_child_future_fulfill` (codegen_async_fulfill.c);
 *   4. the OK HALF of a fallible child's bare `-> Array[T] ! E` — the same
 * `lower_child_future_fulfill`, in its error-union arm
 *      beside the str and struct ok halves, under the `is_err` guard that
 *      keeps the zeroed other half unwalked;
 *   5. a CONTAINER ELEMENT — once per element, from the
 *      three dups below (`velo_cglist_array_dup`, `velo_cgdict_si_array_dup`,
 *      `velo_cgdict_ii_array_dup`), which `container_dup_fn` names for a
 *      List/Dict whose element/value is an array. Those three are in turn
 *      reached by the struct-field copy, the spawn-argument snapshot, the
 *      child fulfill and the channel send — the SAME four sites a scalar
 *      container's dup is reached from, which is the point of routing an
 *      array element through `container_dup_fn` rather than teaching each
 *      site about arrays.
 *
 * NOT a bare `Chan[Array[…]]` ELEMENT: still refused by the checker's
 * array_fence. `push_region_copy_expr`'s ARG_COPY_ARRAY arm is that channel
 * send and is a loud `cg_fail` guard rather than a call — see it for why an
 * unreachable copy would be the wrong thing to write. (A `Chan[List[Array]]`
 * IS admitted, and reaches site 5 through that same emitter's CONTAINER_DUP
 * tail.)
 *
 * A sixth site must be added to this list rather than beside itself.
 *
 * @p velo__dt is the element format — a compile-time constant the emitter
 * passes, exactly as it does to every accessor above, because the descriptor
 * deliberately does not carry it (see this header's opening note).
 *
 * WHAT IS COPIED. The storage block, through `velo_tensor_pack` — dtype.h's
 * ONE materialization rule, shared with the VM's `velo_lang_array_copy`, so
 * the two backends cannot disagree about the contents of a crossed tensor —
 * and the DESCRIPTOR alongside it (rank and extents preserved; offset 0 and
 * row-major strides, because the copy is a fresh compact base rather than a
 * view of somebody else's block). A VIEW crossing is therefore materialized,
 * which is the only sound answer: a view borrows a block owned by the region /
 * arena that is about to die.
 *
 * NULL-SAFE and total, the `velo_cgstr_dup` / `velo_cgarray_new` discipline: a
 * NULL source, an illegal shape, or a failed allocation answers the empty
 * `velo_cg_oom_array` singleton rather than a NULL the next helper of the same
 * statement would dereference. Every accessor bounds-checks, and the singleton
 * fails every bound, so its NULL `data` is unreachable through them.
 *
 * A MOVE-ONLY source (velo_cgarray_mark_move_only) is zeroed: the copy is a
 * move, the one write through @p velo__src.
 */
static inline velo_cgarray *
velo_cgarray_copy(velo_arena_t *velo__arena, int32_t velo__dt,
                  const velo_cgarray *velo__src)
{
    if (velo__src == NULL) {
        return &velo_cg_oom_array;
    }
    int64_t velo__n = velo_tensor_elems(velo__src->velo__shape,
                                        (uint8_t)velo__src->velo__ndim);
    size_t velo__b = velo_array_bytes((velo_dtype_t)velo__dt, velo__n);
    if (velo__b == 0) {
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__a = velo_cgalloc(velo__arena, sizeof *velo__a);
    if (velo__a == NULL) {
        return &velo_cg_oom_array;
    }
    /* a copy of a sensitive array is sensitive (a key's second copy) */
    velo__a->velo__sensitive = velo__src->velo__sensitive;
    velo__a->velo__data = velo__src->velo__sensitive != 0
                              ? velo_cgalloc_sensitive(velo__arena, velo__b)
                              : velo_cgalloc_aligned(velo__arena, velo__b,
                                                     (size_t)VELO_ARRAY_ALIGN);
    if (velo__a->velo__data == NULL) {
        return &velo_cg_oom_array;
    }
    /* The block-alignment contract, asserted at the mint — see
     * velo_array_block_aligned (dtype.h) for why the accel arm's own guard is
     * not a substitute for it. A DEBUG-ONLY detector: it compiles out under
     * NDEBUG, so it catches an allocator regression in every harness that
     * builds generated C (tools/codegen_parity.cflags carries no -DNDEBUG) and
     * in a Debug user build, and nothing at all in a user's release build. It
     * is a development guard, not a runtime safeguard. */
    assert(velo_array_block_aligned(velo__a->velo__data) &&
           "a crossed storage block must keep VELO_ARRAY_ALIGN");
    if (!velo_tensor_pack(velo__a->velo__data, velo__src->velo__data,
                          (velo_dtype_t)velo__dt, velo__src->velo__shape,
                          velo__src->velo__strides, velo__src->velo__off,
                          (uint8_t)velo__src->velo__ndim)) {
        return &velo_cg_oom_array;
    }
    if ((velo__src->velo__sensitive & VELO_CGARRAY_MOVE_ONLY) != 0) {
        /* A move: the source is dead from here (its owner faults). A
         * move-only array is minted compact and never viewed. memset is
         * not elided: the block stays live and is read again. */
        velo_cgarray *velo__from = (velo_cgarray *)velo__src;
        memset(velo__from->velo__data +
                   (size_t)velo__from->velo__off *
                       velo_array_bytes((velo_dtype_t)velo__dt, 1),
               0, velo__b);
    }
    velo__a->velo__off = 0;
    velo__a->velo__count = velo__n;
    velo__a->velo__ndim = velo__src->velo__ndim;
    for (int64_t velo__i = 0; velo__i < velo__src->velo__ndim; velo__i++) {
        velo__a->velo__shape[velo__i] = velo__src->velo__shape[velo__i];
    }
    velo_tensor_row_major_strides(velo__a->velo__shape,
                                  (uint8_t)velo__a->velo__ndim,
                                  velo__a->velo__strides);
    return velo__a;
}

/**
 * `velo_cgarray_copy` THREADED through a deep copy's src->copy map @p
 * velo__seen: an array reached twice in one copy --
 * two struct fields, two list elements, a field and a capture -- copies ONCE,
 * as the VM's cow_map keeps it (vm.c's ARRAY deepcopy arm, threaded in the
 * same commit). A view is keyed by its own descriptor, so two views of one
 * base stay two arrays. The OOM singleton is never recorded. NULL-safe like
 * the copy itself.
 */
static inline velo_cgarray *
velo_cgarray_copy__rec(velo_arena_t *velo__arena, int32_t velo__dt,
                       const velo_cgarray *velo__src,
                       velo_cgdict_ii *velo__seen)
{
    if (velo__src == NULL) {
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__hit =
        (velo_cgarray *)velo_cgseen_get(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return velo__hit;
    }
    velo_cgarray *velo__c = velo_cgarray_copy(velo__arena, velo__dt, velo__src);
    if (velo__c == &velo_cg_oom_array) {
        return velo__c;
    }
    return (velo_cgarray *)velo_cgseen_put(velo__arena, velo__seen, velo__src,
                                           velo__c);
}

/**
 * DEEP-COPY a `List[Array[T]]` / `Set`-shaped slot list into @p velo__arena
 * (C1b) — the CONTAINER-ELEMENT half of the crossing copy.
 *
 * `velo_cglist_i64_dup` copies the slots RAW, which is right for an `int`
 * element and catastrophic for a by-reference one: every slot here holds a
 * `velo_cgarray *` into the SOURCE arena, so a raw slot copy hands the
 * consumer N dangling descriptors that print the right numbers until the
 * memory is reused. `velo_cglist_str_dup` (per-element `velo_cgstr_dup`) and
 * `velo_cglist_proto_dup` (per-element `velo_cgproto_copy`, LG-S6) are the two
 * existing shapes of the same answer; this is the third, and it calls
 * `velo_cgarray_copy` — THE one crossing copy — once per element, so a VIEW
 * element is materialized exactly as a bare crossing one is.
 *
 * @p velo__dt is the ELEMENT FORMAT, passed the way every other array helper
 * takes it (a compile-time constant, between the arena and the value): the
 * descriptor deliberately carries no dtype, and the LIST carries no element
 * type at all. `container_dup_dtype_name` (codegen_copy_internal.h) is the ONE
 * place the emitters decide to write that argument.
 *
 * NULL-safe, and OOM degrades exactly as `velo_cglist_str_dup` does (the
 * `_new`/`_append` pair answer the shared OOM sentinel list).
 */
static inline velo_list_i64 *
velo_cglist_array_dup__rec(velo_arena_t *velo__arena, int32_t velo__dt,
                           const velo_list_i64 *velo__s,
                           velo_cgdict_ii *velo__seen)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_list_i64 *velo__r =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        velo_cgarray *velo__e = velo_cgarray_copy__rec(
            velo__arena, velo__dt,
            (const velo_cgarray *)velo__s->velo__items[velo__k], velo__seen);
        velo_cglist_i64_append(velo__arena, velo__r, (int64_t)velo__e);
    }
    return velo__r;
}

/** `velo_cglist_array_dup__rec` under a FRESH map:
 * two elements naming one array stay one array in the copy, as the VM's
 * cow_map keeps them. */
static inline velo_list_i64 *
velo_cglist_array_dup(velo_arena_t *velo__arena, int32_t velo__dt,
                      const velo_list_i64 *velo__s)
{
    return velo_cglist_array_dup__rec(
        velo__arena, velo__dt, velo__s,
        velo_cgdict_ii_new(velo__arena, (const int64_t *)0, (const int64_t *)0,
                           0));
}

/** DEEP-COPY a `Dict[str, Array[T]]` into @p velo__arena — the str-keyed twin
 * of `velo_cglist_array_dup` above, and the reason the DICT axis could not
 * simply reuse `velo_cgdict_si_dup`: that one dups the KEYS and copies the
 * VALUE SLOTS raw (its own doc says the boundary gate admits only a by-value
 * scalar value), so an array value would cross as a borrowed pointer. Keys are
 * dup'd here identically; only the value copy differs. NULL-safe. */
static inline velo_cgdict *
velo_cgdict_si_array_dup__rec(velo_arena_t *velo__arena, int32_t velo__dt,
                              const velo_cgdict *velo__s,
                              velo_cgdict_ii *velo__seen)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_cgdict *velo__d =
        velo_cgdict_new(velo__arena, (velo_cgstr **)0, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        velo_cgarray *velo__v = velo_cgarray_copy__rec(
            velo__arena, velo__dt,
            (const velo_cgarray *)velo__s->velo__values[velo__k], velo__seen);
        velo_cgdict_copy_entry(velo__arena, velo__d, velo__s, velo__k,
                               (int64_t)velo__v);
    }
    return velo__d;
}

/** `velo_cgdict_si_array_dup__rec` under a FRESH map. */
static inline velo_cgdict *
velo_cgdict_si_array_dup(velo_arena_t *velo__arena, int32_t velo__dt,
                         const velo_cgdict *velo__s)
{
    return velo_cgdict_si_array_dup__rec(
        velo__arena, velo__dt, velo__s,
        velo_cgdict_ii_new(velo__arena, (const int64_t *)0, (const int64_t *)0,
                           0));
}

/** DEEP-COPY a `Dict[int, Array[T]]` (and every int-valued key kind — bool,
 * enum, char — which all ride `velo_cgdict_ii`) into @p velo__arena. The
 * int-keyed twin of the two above: keys are by-value slots, values are
 * per-element `velo_cgarray_copy`. NULL-safe. */
static inline velo_cgdict_ii *
velo_cgdict_ii_array_dup__rec(velo_arena_t *velo__arena, int32_t velo__dt,
                              const velo_cgdict_ii *velo__s,
                              velo_cgdict_ii *velo__seen)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_cgdict_ii *velo__d = velo_cgdict_ii_new(
        velo__arena, (const int64_t *)0, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        velo_cgarray *velo__v = velo_cgarray_copy__rec(
            velo__arena, velo__dt,
            (const velo_cgarray *)velo__s->velo__values[velo__k], velo__seen);
        velo_cgdict_ii_set(velo__arena, velo__d, velo__s->velo__keys[velo__k],
                           (int64_t)velo__v);
    }
    return velo__d;
}

/** `velo_cgdict_ii_array_dup__rec` under a FRESH map. */
static inline velo_cgdict_ii *
velo_cgdict_ii_array_dup(velo_arena_t *velo__arena, int32_t velo__dt,
                         const velo_cgdict_ii *velo__s)
{
    return velo_cgdict_ii_array_dup__rec(
        velo__arena, velo__dt, velo__s,
        velo_cgdict_ii_new(velo__arena, (const int64_t *)0, (const int64_t *)0,
                           0));
}

/** Resolve @p velo__idx against the view — the ONE index rule
 * (`velo_tensor_offset`, which the VM calls too), plus the rank test. Latches
 * and answers false on a violation, so every accessor below is one bounds
 * check and one access, the cgobj.h discipline. */
static inline bool
velo_cgarray_at(const velo_cgarray *velo__a, const int64_t *velo__idx,
                int64_t velo__n, int64_t *velo__out,
                velo_error_code_t *velo__err)
{
    if (velo__n != velo__a->velo__ndim ||
        !velo_tensor_offset(velo__a->velo__shape, velo__a->velo__strides,
                            (uint8_t)velo__a->velo__ndim, velo__a->velo__off,
                            velo__idx, velo__out)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
        return false;
    }
    return true;
}

/** The element at @p velo__idx as a `double` (a float-class dtype). A negative
 * component counts from the end of its own axis; out of range latches and
 * yields 0.0. */
static inline double
velo_cgarray_get_f64(const velo_cgarray *velo__a, int32_t velo__dt,
                     const int64_t *velo__idx, int64_t velo__n,
                     velo_error_code_t *velo__err)
{
    int64_t velo__o = 0;
    if (!velo_cgarray_at(velo__a, velo__idx, velo__n, &velo__o, velo__err)) {
        return 0.0;
    }
    return velo_dtype_load_f64(velo__a->velo__data, (velo_dtype_t)velo__dt,
                               (size_t)velo__o);
}

/** The element at @p velo__idx as an `int64_t` (an integer-class dtype). */
static inline int64_t
velo_cgarray_get_i64(const velo_cgarray *velo__a, int32_t velo__dt,
                     const int64_t *velo__idx, int64_t velo__n,
                     velo_error_code_t *velo__err)
{
    int64_t velo__o = 0;
    if (!velo_cgarray_at(velo__a, velo__idx, velo__n, &velo__o, velo__err)) {
        return 0;
    }
    return velo_dtype_load_i64(velo__a->velo__data, (velo_dtype_t)velo__dt,
                               (size_t)velo__o);
}

/** Store @p velo__v at @p velo__idx, NARROWED to the format (round to nearest,
 * ties to even). Out of range latches and writes nothing.
 *
 * THE NATIVE HALF OF THE NUMERICAL GUARD — the twin of the
 * float arm in `velo_lang_array_set`, and the only place the emitted C stores
 * a float element, views included (a view differs in its shape and offset, not
 * in how an element is written). Disarmed it is a relaxed load and a
 * predictable branch; armed it latches `VELO_ERROR_TRAP_NUMERIC` — its own
 * code, since natively a fault carries a code and a position and no message,
 * so reusing the generic runtime code would make "a NaN reached your tensor"
 * indistinguishable from an out-of-range index. The write is refused, so a
 * trapped array never holds the value that ended the task.
 *
 * The INTEGER twin below does not have this branch and cannot be given one by
 * accident: the emitter picks the family from `velo_dtype_class` at one site,
 * so an integer-class dtype never reaches here (trap.h states the argument). */
static inline void
velo_cgarray_set_f64(velo_cgarray *velo__a, int32_t velo__dt,
                     const int64_t *velo__idx, int64_t velo__n, double velo__v,
                     velo_error_code_t *velo__err)
{
    int64_t velo__o = 0;
    if (!velo_cgarray_at(velo__a, velo__idx, velo__n, &velo__o, velo__err)) {
        return;
    }
    velo_lang_trap_t velo__trp = velo_lang_trap_check(velo__v);
    if (velo__trp != VELO_LANG_TRAP_NONE) {
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_TRAP_NUMERIC,
                                     velo__trp == VELO_LANG_TRAP_NAN
                                         ? VELO_LANG_FAULT_TENSOR_TRAP_NAN
                                         : VELO_LANG_FAULT_TENSOR_TRAP_INF);
        return;
    }
    velo_dtype_store_f64(velo__a->velo__data, (velo_dtype_t)velo__dt,
                         (size_t)velo__o, velo__v);
}

/** Store @p velo__v at @p velo__idx, WRAPPING two's-complement into the format
 * (dtype.h's integer contract, shared with the VM). */
static inline void
velo_cgarray_set_i64(velo_cgarray *velo__a, int32_t velo__dt,
                     const int64_t *velo__idx, int64_t velo__n, int64_t velo__v,
                     velo_error_code_t *velo__err)
{
    int64_t velo__o = 0;
    if (!velo_cgarray_at(velo__a, velo__idx, velo__n, &velo__o, velo__err)) {
        return;
    }
    velo_dtype_store_i64(velo__a->velo__data, (velo_dtype_t)velo__dt,
                         (size_t)velo__o, velo__v);
}

/** A fresh view object over @p velo__a's block — the shared half of the three
 * view constructors. The block is BORROWED; natively there is nothing to own,
 * so "zero-copy" is simply that `velo__data` is copied and the elements are
 * not.
 *
 * A COMPLETE CLONE OF @p velo__a, not just its data pointer, and the caller
 * then overwrites what its own operation changes. `velo_cgalloc` hands back
 * UNINITIALISED arena memory, so a partial fill left `velo__ndim` /
 * `velo__shape` / `velo__strides` holding whatever the arena last held — and
 * `velo_cgarray_transpose` has no fault path of its own, so a view of the OOM
 * array reached a caller that read `->velo__shape[0]` off garbage, and a
 * garbage `velo__ndim > VELO_TENSOR_MAX_RANK` would have walked
 * `velo_tensor_offset` past the end of the struct (found in review). Cloning
 * makes the degraded result a well-formed copy of whatever it was taken of.
 *
 * @return NULL when the ARENA is exhausted — distinct from a view OF the OOM
 *         array, which is a perfectly formed object whose extents are zero.
 *         Overloading `velo__data == NULL` conflated the two. */
static inline velo_cgarray *
velo_cgarray_view(velo_arena_t *velo__arena, const velo_cgarray *velo__a)
{
    velo_cgarray *velo__v = velo_cgalloc(velo__arena, sizeof *velo__v);
    if (velo__v == NULL) {
        return (velo_cgarray *)0;
    }
    *velo__v = *velo__a;
    return velo__v;
}

/** `t.reshape[...]()` — the same elements under a new shape. Faults when
 * @p velo__a is not CONTIGUOUS (only a transposed view is not) or when the
 * requested shape does not hold as many elements as the source.
 *
 * BOTH CONDITIONS ARE REACHABLE: a target extent that is only
 * known at run time (`a.reshape[rows, cols]()`) moves the count agreement out
 * of the checker, which until then proved it statically. The VM's wording
 * differs between the two (and the count-mismatch message bakes in the two
 * counts), so these are two checks, matching the
 * VM's own order (count agreement first, contiguity second) exactly. */
static inline velo_cgarray *
velo_cgarray_reshape(velo_arena_t *velo__arena, const velo_cgarray *velo__a,
                     const int64_t *velo__shape, int64_t velo__nd,
                     velo_error_code_t *velo__err)
{
    int64_t velo__n = velo_tensor_elems(velo__shape, (uint8_t)velo__nd);
    if (velo__n < 0 || velo__n != velo__a->velo__count) {
        if (*velo__err == VELO_SUCCESS) {
            *velo__err = VELO_ERROR_LANG_RUNTIME;
        }
        velo_cgmsgf(VELO_LANG_FAULT_RESHAPE_COUNT_FMT,
                    (long long)velo__a->velo__count, (long long)velo__n);
        return &velo_cg_oom_array;
    }
    if (!velo_tensor_contiguous(velo__a->velo__shape, velo__a->velo__strides,
                                (uint8_t)velo__a->velo__ndim)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_RESHAPE_NOT_CONTIGUOUS);
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__v = velo_cgarray_view(velo__arena, velo__a);
    if (velo__v == (velo_cgarray *)0) {
        return &velo_cg_oom_array;
    }
    velo__v->velo__off = velo__a->velo__off;
    velo__v->velo__count = velo__n;
    velo__v->velo__ndim = velo__nd;
    for (int64_t velo__i = 0; velo__i < velo__nd; velo__i++) {
        velo__v->velo__shape[velo__i] = velo__shape[velo__i];
    }
    velo_tensor_row_major_strides(velo__v->velo__shape, (uint8_t)velo__nd,
                                  velo__v->velo__strides);
    return velo__v;
}

/** `t.transpose()` — every axis reversed. Total at every rank. */
static inline velo_cgarray *
velo_cgarray_transpose(velo_arena_t *velo__arena, const velo_cgarray *velo__a)
{
    velo_cgarray *velo__v = velo_cgarray_view(velo__arena, velo__a);
    if (velo__v == (velo_cgarray *)0) {
        return &velo_cg_oom_array;
    }
    velo__v->velo__off = velo__a->velo__off;
    velo__v->velo__count = velo__a->velo__count;
    velo__v->velo__ndim = velo__a->velo__ndim;
    for (int64_t velo__i = 0; velo__i < velo__a->velo__ndim; velo__i++) {
        int64_t velo__j = velo__a->velo__ndim - 1 - velo__i;
        velo__v->velo__shape[velo__i] = velo__a->velo__shape[velo__j];
        velo__v->velo__strides[velo__i] = velo__a->velo__strides[velo__j];
    }
    return velo__v;
}

/** `t[i]` at a RUN-TIME index — the RANK-REDUCING view (classifier
 * slice C6). `velo__n` indices (fewer than the rank) name a position on the
 * LEADING axes; the result is a view of rank `ndim - n` over the axes that
 * remain. The VM's twin is `velo_lang_array_row`.
 *
 * THE INDEX RULE IS THE ELEMENT ACCESSOR'S, because it is the same function:
 * `velo_tensor_offset` over the first `velo__n` axes — negative counts from
 * the end of its own axis, out of range faults on the same bound. So
 * `x[i][j]` is in range exactly when `x[i, j]` is, on both backends, with no
 * second copy of the rule to drift.
 *
 * The remaining axes are inherited shape-and-stride together, so a row of a
 * row-major base is contiguous (it fuses, and a row RANGE reaches the accel
 * kernel's leading-dimension form) while a row of a transposed view stays
 * strided and takes the pure core's path. */
static inline velo_cgarray *
velo_cgarray_row(velo_arena_t *velo__arena, const velo_cgarray *velo__a,
                 const int64_t *velo__idx, int64_t velo__n,
                 velo_error_code_t *velo__err)
{
    int64_t velo__off = 0;
    if (velo__n <= 0 || velo__n >= velo__a->velo__ndim ||
        !velo_tensor_offset(velo__a->velo__shape, velo__a->velo__strides,
                            (uint8_t)velo__n, velo__a->velo__off, velo__idx,
                            &velo__off)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__v = velo_cgarray_view(velo__arena, velo__a);
    if (velo__v == (velo_cgarray *)0) {
        return &velo_cg_oom_array;
    }
    velo__v->velo__off = velo__off;
    velo__v->velo__ndim = velo__a->velo__ndim - velo__n;
    for (int64_t velo__i = 0; velo__i < velo__v->velo__ndim; velo__i++) {
        velo__v->velo__shape[velo__i] = velo__a->velo__shape[velo__n + velo__i];
        velo__v->velo__strides[velo__i] =
            velo__a->velo__strides[velo__n + velo__i];
    }
    velo__v->velo__count =
        velo_tensor_elems(velo__v->velo__shape, (uint8_t)velo__v->velo__ndim);
    return velo__v;
}

/** `t.slice[lo, hi]()` / `t.slice[lo, hi, step]()` — the half-open range on
 * axis 0, strided by `step` (1 for the two-arg spelling), rank preserved.
 * The RANGE is an offset, not a copy — `lo` never touches the
 * strides — but `step` DOES: multiplying axis 0's stride is what turns "every
 * element" into "every step-th element" with no copy, so a slice of a
 * transposed view stays transposed and a slice of a slice composes by
 * addition (and, now, by multiplication on the stride). `step` is always
 * positive here: the checker folds it at compile time and refuses zero or
 * negative there (a negative tensor slice step is DEFERRED), so the
 * `<= 0` arm below is a defensive re-check of a property a compiling program
 * can never violate — the same posture `velo_tensor_slice_ok` already
 * documents for `lo`/`hi`. */
static inline velo_cgarray *
velo_cgarray_slice(velo_arena_t *velo__arena, const velo_cgarray *velo__a,
                   int64_t velo__lo, int64_t velo__hi, int64_t velo__step,
                   velo_error_code_t *velo__err)
{
    if (!velo_tensor_slice_ok(velo__a->velo__shape[0], velo__lo, velo__hi) ||
        velo__step <= 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SLICE_RANGE);
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__v = velo_cgarray_view(velo__arena, velo__a);
    if (velo__v == (velo_cgarray *)0) {
        return &velo_cg_oom_array;
    }
    velo__v->velo__off =
        velo__a->velo__off + velo__lo * velo__a->velo__strides[0];
    velo__v->velo__ndim = velo__a->velo__ndim;
    for (int64_t velo__i = 0; velo__i < velo__a->velo__ndim; velo__i++) {
        velo__v->velo__shape[velo__i] = velo__a->velo__shape[velo__i];
        velo__v->velo__strides[velo__i] = velo__a->velo__strides[velo__i];
    }
    /* Integer ceil of a positive step; step == 1 reduces to the unchanged
     * `hi - lo`. `1 + (hi - lo - 1) / step`, not `(hi - lo + step - 1) /
     * step`: `velo_tensor_slice_ok` above already guarantees `hi > lo`, so
     * `hi - lo - 1` cannot be negative, and this form never adds `step`
     * before dividing — the other form is signed-overflow UB for a step near
     * INT64_MAX when this header is included somewhere not built with
     * `-fwrapv` (found in review; the checker now also bounds a folded step
     * to VELO_ARRAY_MAX_LEN, but this formula does not depend on that guard
     * staying in place). */
    velo__v->velo__shape[0] = 1 + (velo__hi - velo__lo - 1) / velo__step;
    velo__v->velo__strides[0] = velo__a->velo__strides[0] * velo__step;
    velo__v->velo__count =
        velo_tensor_elems(velo__v->velo__shape, (uint8_t)velo__v->velo__ndim);
    return velo__v;
}

/* ------------------------------------------------------------------------ */
/* THE COMPUTE KERNELS — the emitted program's half.          */
/*                                                                           */
/* Each one is the same three steps the VM's `velo_lang_array_*` wrappers    */
/* take (array.c): build the borrowed ref, mint the result, call the SHARED  */
/* CORE in tensorkern.h. Nothing here computes, which is the whole point —   */
/* an arithmetic rule that existed twice could answer twice, and a           */
/* codegen-parity case would diff clean on both wrong answers.               */
/*                                                                           */
/* THE OUTPUT SHAPE IS DERIVED FROM THE OPERANDS AT RUN TIME rather than     */
/* emitted as a literal: the checker already proved it, so a second spelling */
/* on this side could only ever disagree with the first. Only the DTYPE      */
/* comes from the emitter, because it is a compile-time constant that lets   */
/* the C compiler fold the accessors' switch.                                */
/* ------------------------------------------------------------------------ */

/** A borrowed description of @p a for the shared core (the twin of array.c's
 * `array_ref`).
 *
 * ONE ASYMMETRY WORTH KNOWING, because tensorkern.h's stated posture is only
 * half true on this side. The kernels test `a->dtype != out->dtype` so that a
 * dtype mismatch is a REFUSAL rather than a stray read in the wrong storage
 * format — and on the VM that test can actually fire, because `array_ref`
 * reads each array's OWN recorded dtype. Here the emitter passes ONE
 * compile-time `VELO_DTYPE_x` constant for the result and both operands (which
 * is what lets the C compiler fold the accessors' switch, and is the reason
 * `velo_cgarray` carries no dtype at all), so the kernels' dtype arm is
 * structurally unreachable natively: the agreement rests on the checker having
 * proved it plus that single constant being emitted once.
 *
 * The fused loop inherits the same shape — `velo_cgtensor_fuse_ok` compares
 * rank and extents and CANNOT compare dtype, for the same reason. So the
 * kernels' dtype refusal is a VM-only net, and this is recorded rather than
 * closed with a struct field: storing the dtype would put back exactly the
 * per-object tag T3 removed, to catch an emitter bug the checker already
 * refuses. */
static inline velo_tensor_ref_t
velo_cgarray_ref(const velo_cgarray *velo__a, int32_t velo__dt)
{
    velo_tensor_ref_t velo__r;
    velo__r.data = velo__a->velo__data;
    velo__r.shape = velo__a->velo__shape;
    velo__r.strides = velo__a->velo__strides;
    velo__r.off = velo__a->velo__off;
    velo__r.dtype = (velo_dtype_t)velo__dt;
    velo__r.ndim = (uint8_t)velo__a->velo__ndim;
    return velo__r;
}

/* `str(Array[U8])` -> a COPY of the block's bytes. The
 * mirror of native.c's nat_str array arm, down to the fast path.
 *
 * A STRIDED VIEW IS COPIED THROUGH ITS STRIDES rather than refused: `str()` is
 * a READ, so the correct value exists for a strided slice exactly as it does
 * for the whole block (not ""). Only the
 * `@extern` boundary refuses one, because there a bare pointer and a length
 * are a promise about memory a strided view cannot keep.
 *
 * NUL-terminated for C interop, but the LENGTH is what velo reads — an
 * embedded NUL is data here, exactly as in any other velo str.
 *
 * Defined BELOW velo_cgarray_ref, which it calls; the dtype is passed as the
 * U8 constant because a velo_cgarray carries none (cgarray.h's own asymmetry
 * note), and the checker has already fixed it to U8 at every call site. */
static inline velo_cgstr *
velo_cgstr_from_u8_array(velo_arena_t *velo__arena, velo_cgarray *velo__a)
{
    if (velo__a == NULL || velo__a->velo__data == NULL) {
        return velo_cgstr_wrap(velo__arena,
                               (char *)velo_cgalloc(velo__arena, 1), 0);
    }
    int64_t velo__n = velo__a->velo__count;
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo_tensor_ref_t velo__r = velo_cgarray_ref(velo__a, VELO_DTYPE_U8);
    if (velo_tensor_ref_is_byte_block(&velo__r)) {
        const unsigned char *velo__src =
            velo__a->velo__data + velo__a->velo__off;
        if (velo__n > 0) {
            memcpy(velo__buf, velo__src, (size_t)velo__n);
        }
    } else {
        bool velo__c = velo_tensor_ref_contiguous(&velo__r);
        for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
            velo__buf[velo__k] =
                (char)velo__a
                    ->velo__data[velo_tensor_lin(&velo__r, velo__k, velo__c)];
        }
    }
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}

/* `a.to_le_bytes()` -> a bytes value of the block's elements, row-major,
 * little-endian (velo/lang/bytesconv.h, the core the VM's row calls). */
static inline velo_cgstr *
velo_cgarray_to_le_bytes(velo_arena_t *velo__arena, int32_t velo__dt,
                         velo_cgarray *velo__a)
{
    velo_tensor_ref_t velo__r = velo_cgarray_ref(velo__a, velo__dt);
    size_t velo__n = velo_bytesconv_size(&velo__r);
    if (velo__a->velo__data == NULL) {
        return &velo_cg_oom_str;
    }
    char *velo__buf = velo_cgalloc(velo__arena, velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    (void)velo_bytesconv_encode((unsigned char *)velo__buf, &velo__r,
                                velo_bytesconv_swap_needed());
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, (int64_t)velo__n);
}

/* `Array[<dt>].from_le_bytes(b)` -> a new rank-1 block of `len(b)` over the
 * element size elements; a length that is not one latches the fault the VM's
 * row raises, worded by velo_bytesconv_count_fault. */
static inline velo_cgarray *
velo_cgarray_from_le_bytes(velo_arena_t *velo__arena, int32_t velo__dt,
                           const velo_cgstr *velo__b,
                           velo_error_code_t *velo__err)
{
    int64_t velo__len = velo__b != NULL ? velo__b->velo__len : 0;
    int64_t velo__n = velo_bytesconv_count((velo_dtype_t)velo__dt, velo__len);
    if (velo__n < 0) {
        if (*velo__err == VELO_SUCCESS) {
            char velo__msg[160];
            *velo__err = VELO_ERROR_LANG_RUNTIME;
            velo_bytesconv_count_fault(velo__msg, sizeof velo__msg,
                                       (velo_dtype_t)velo__dt, velo__len);
            velo_cgmsgf("%s", velo__msg);
        }
        return &velo_cg_oom_array;
    }
    velo_cgarray *velo__a =
        velo_cgarray_new(velo__arena, velo__dt, &velo__n, 1, velo__err);
    if (velo__a->velo__data == NULL) {
        return velo__a;
    }
    velo_tensor_ref_t velo__r = velo_cgarray_ref(velo__a, velo__dt);
    (void)velo_bytesconv_decode(&velo__r,
                                (const unsigned char *)velo__b->velo__bytes,
                                velo_bytesconv_swap_needed());
    return velo__a;
}

/** Latch @p velo__st's refusal, if any. A trapped element gets the numerical
 * guard's OWN code — the same one `velo_cgarray_set_f64` latches — so that "a
 * NaN reached your tensor" stays distinguishable from an index violation, and
 * a shape disagreement gets the generic runtime code. Returns true when the
 * kernel completed. */
static inline bool
velo_cgtensor_ok(velo_tensor_kern_t velo__st, velo_error_code_t *velo__err)
{
    if (velo__st == VELO_TENSOR_KERN_OK) {
        return true;
    }
    if (velo__st == VELO_TENSOR_KERN_DIVZERO) {
        /* DIVZERO takes the GENERIC runtime fault AND the scalar operator's
         * exact wording — the same one `velo_cgdiv_f`
         * raises, so `x / 0.0` latches the identical code and text whether
         * `x` is a `float` or an `F32` element. */
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_DIV_ZERO);
    } else if (velo__st == VELO_TENSOR_KERN_MODZERO) {
        /* `%` raises `velo_cgmod_*`'s own wording. */
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_MOD_ZERO);
    } else if (velo__st == VELO_TENSOR_KERN_SHAPE) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_SHAPE);
    } else if (velo__st == VELO_TENSOR_KERN_INDEX) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
    } else if (velo__st == VELO_TENSOR_KERN_EMPTY) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_EMPTY);
    } else if (velo__st == VELO_TENSOR_KERN_K_RANGE) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_TOP_K_RANGE);
    } else {
        /* Only the numerical guard's two verdicts (NAN/INF) carry
         * TRAP_NUMERIC — its own code, distinguishable from an index
         * violation. */
        (void)velo_cgfault_kind_code(velo__err, VELO_ERROR_TRAP_NUMERIC,
                                     velo__st == VELO_TENSOR_KERN_NAN
                                         ? VELO_LANG_FAULT_TENSOR_TRAP_NAN
                                         : VELO_LANG_FAULT_TENSOR_TRAP_INF);
    }
    return false;
}

/** `a + b` / `a - b` / `a * b` / `a / b`, elementwise into a NEW block.
 * @p velo__op is a @ref velo_tensor_op_t. */
static inline velo_cgarray *
velo_cgtensor_binop(velo_arena_t *velo__arena, int32_t velo__op,
                    int32_t velo__dt, const velo_cgarray *velo__a,
                    const velo_cgarray *velo__b, velo_error_code_t *velo__err)
{
    /* THE RESULT SHAPE IS THE BROADCAST (numpy's rule), through
     * the SAME `velo_tensor_bcast_shape` array.c's `velo_lang_array_binop`
     * allocates with — a stretched operand's own extent is 1 on the axis the
     * result is widest on, so taking the left operand's shape (what a naive
     * pass would do) would mint a block the kernel then has to refuse. A pair
     * with no broadcast shape is refused here, because there is no shape to
     * allocate with. */
    int64_t velo__bs[VELO_TENSOR_MAX_RANK];
    uint8_t velo__bn = 0;
    velo_cgarray *velo__o;
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    velo_tensor_ref_t velo__rb;
    if (!velo_tensor_bcast_shape(velo__bs, &velo__bn, velo__a->velo__shape,
                                 (uint8_t)velo__a->velo__ndim,
                                 velo__b->velo__shape,
                                 (uint8_t)velo__b->velo__ndim)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_SHAPE);
        return &velo_cg_oom_array;
    }
    velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__bs, velo__bn, velo__err);
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o; /* the OOM/bad-shape singleton, already latched */
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    velo__rb = velo_cgarray_ref(velo__b, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_binop((velo_tensor_op_t)velo__op,
                                            &velo__ro, &velo__ra, &velo__rb),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t <op> s` (or `s <op> t` when @p velo__sr is 0) on a FLOAT-format tensor
 * and one BROADCAST SCALAR, into a NEW block of the tensor's own shape. The
 * emitter passes `velo__sr` as a literal so the branch folds, and passes the
 * scalar as the `double` the program's `float` already is — never pre-narrowed
 * to the storage format, which would be a second rounding point (@ref
 * velo_tensor_binop_sf holds the rule). */
static inline velo_cgarray *
velo_cgtensor_binop_sf(velo_arena_t *velo__arena, int32_t velo__op,
                       int32_t velo__dt, const velo_cgarray *velo__a,
                       double velo__s, int velo__sr,
                       velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o; /* the OOM/bad-shape singleton, already latched */
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_binop_sf((velo_tensor_op_t)velo__op,
                                               &velo__ro, &velo__ra, velo__s,
                                               velo__sr != 0),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** The INTEGER-format twin of @ref velo_cgtensor_binop_sf. Its scalar is an
 * `int` because a float scalar against an integer-dtype tensor is a compile
 * error, and it can never carry `/` for the same reason. */
static inline velo_cgarray *
velo_cgtensor_binop_si(velo_arena_t *velo__arena, int32_t velo__op,
                       int32_t velo__dt, const velo_cgarray *velo__a,
                       int64_t velo__s, int velo__sr,
                       velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_binop_si((velo_tensor_op_t)velo__op,
                                               &velo__ro, &velo__ra, velo__s,
                                               velo__sr != 0),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.relu()` — a NEW block of the receiver's own shape and format. */
static inline velo_cgarray *
velo_cgtensor_relu(velo_arena_t *velo__arena, int32_t velo__dt,
                   const velo_cgarray *velo__a, velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_relu(&velo__ro, &velo__ra), velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.abs()` — a NEW block of the receiver's own shape and format. */
static inline velo_cgarray *
velo_cgtensor_abs(velo_arena_t *velo__arena, int32_t velo__dt,
                  const velo_cgarray *velo__a, velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_abs(&velo__ro, &velo__ra), velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** The elementwise unary family (`velo_tensor_unary_op_t`: `t.exp()`,
 * `t.erf()`, `t.sqrt()`, ...), a NEW block of the
 * receiver's own shape and (FLOAT-CLASS ONLY) format. @p velo__op is a
 * `velo_tensor_unary_op_t` the emitter passes as a literal, the same
 * ONE-function-plus-selector economy `velo_cgtensor_binop_sf` takes for its
 * own `velo__op`, rather than one near-identical entry point each. */
static inline velo_cgarray *
velo_cgtensor_unaryfn(velo_arena_t *velo__arena, int32_t velo__op,
                      int32_t velo__dt, const velo_cgarray *velo__a,
                      velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_unaryfn((velo_tensor_unary_op_t)velo__op,
                                              &velo__ro, &velo__ra),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `a.matmul(b)` — a NEW `[a rows, b columns]` block. @p velo__accel is the
 * SURFACE NAME the program wrote: 0 for `matmul` (exact, the T5 contract) and
 * 1 for `matmul_accel` (T6-3, which may reach a delegate and reassociate the
 * reduction). The emitter passes a literal, so the branch folds. */
static inline velo_cgarray *
velo_cgtensor_matmul(velo_arena_t *velo__arena, int32_t velo__dt,
                     const velo_cgarray *velo__a, const velo_cgarray *velo__b,
                     int velo__accel, velo_error_code_t *velo__err)
{
    int64_t velo__shape[2];
    velo_cgarray *velo__o;
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    velo_tensor_ref_t velo__rb;
    if (velo__a->velo__ndim != 2 ||
        (velo__b->velo__ndim != 2 && velo__b->velo__ndim != 1)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_SHAPE);
        return &velo_cg_oom_array;
    }
    velo__shape[0] = velo__a->velo__shape[0];
    velo__shape[1] = velo__b->velo__ndim == 2 ? velo__b->velo__shape[1] : 0;
    velo__o = velo_cgarray_new(velo__arena, velo__dt, velo__shape,
                               velo__b->velo__ndim, velo__err);
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    velo__rb = velo_cgarray_ref(velo__b, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_matmul(&velo__ro, &velo__ra, &velo__rb,
                                             velo__accel != 0),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.softmax(axis=k, causal=c)` — a NEW block of the receiver's shape and
 * format; a run-time axis out of range, or a causal mask on more rows than
 * columns, faults like any other run-time shape disagreement. */
static inline velo_cgarray *
velo_cgtensor_softmax(velo_arena_t *velo__arena, int32_t velo__dt,
                      const velo_cgarray *velo__a, int64_t velo__axis,
                      bool velo__causal, velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(
            velo_tensor_softmax(&velo__ro, &velo__ra, velo__axis, velo__causal),
            velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.layer_norm(g, b, eps=e)` (@p velo__b non-NULL) / `t.rms_norm(g,
 * eps=e)` (@p velo__b NULL) — a NEW block of the receiver's shape and format;
 * a scale or shift of the wrong length faults like any other run-time shape
 * disagreement. */
static inline velo_cgarray *
velo_cgtensor_norm(velo_arena_t *velo__arena, int32_t velo__dt,
                   const velo_cgarray *velo__a, const velo_cgarray *velo__g,
                   const velo_cgarray *velo__b, double velo__eps,
                   velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    velo_tensor_ref_t velo__rg;
    velo_tensor_ref_t velo__rb;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    velo__rg = velo_cgarray_ref(velo__g, velo__dt);
    if (velo__b != (const velo_cgarray *)0) {
        velo__rb = velo_cgarray_ref(velo__b, velo__dt);
    }
    if (!velo_cgtensor_ok(
            velo_tensor_norm(&velo__ro, &velo__ra, &velo__rg,
                             velo__b != (const velo_cgarray *)0 ? &velo__rb : 0,
                             velo__eps),
            velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.take(ids)` — a NEW block of the receiver's format: the elements (rank
 * 1) or rows (rank 2) at @p velo__ids (a `List[int]`), in order; an id out of
 * range faults as an element read does. */
static inline velo_cgarray *
velo_cgtensor_take(velo_arena_t *velo__arena, int32_t velo__dt,
                   const velo_cgarray *velo__a, const velo_list_i64 *velo__ids,
                   velo_error_code_t *velo__err)
{
    int64_t velo__shape[2];
    velo_cgarray *velo__o;
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__a->velo__ndim < 1 || velo__a->velo__ndim > 2) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_SHAPE);
        return &velo_cg_oom_array;
    }
    velo__shape[0] = velo__ids->velo__len;
    velo__shape[1] = velo__a->velo__ndim == 2 ? velo__a->velo__shape[1] : 0;
    velo__o = velo_cgarray_new(velo__arena, velo__dt, velo__shape,
                               velo__a->velo__ndim, velo__err);
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_take(&velo__ro, &velo__ra,
                                           velo__ids->velo__items,
                                           velo__ids->velo__len),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.max()` of a float-format receiver; an empty one faults (0.0). */
static inline double
velo_cgtensor_max_f(int32_t velo__dt, const velo_cgarray *velo__a,
                    velo_error_code_t *velo__err)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    double velo__v = 0.0;
    (void)velo_cgtensor_ok(velo_tensor_max_f(&velo__ra, &velo__v), velo__err);
    return velo__v;
}

/** `t.max()` of an integer-format receiver; an empty one faults (0). */
static inline int64_t
velo_cgtensor_max_i(int32_t velo__dt, const velo_cgarray *velo__a,
                    velo_error_code_t *velo__err)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    int64_t velo__v = 0;
    (void)velo_cgtensor_ok(velo_tensor_max_i(&velo__ra, &velo__v), velo__err);
    return velo__v;
}

/** `t.argmax()`: the row-major position of the first maximum; an empty
 * receiver faults (0). */
static inline int64_t
velo_cgtensor_argmax(int32_t velo__dt, const velo_cgarray *velo__a,
                     velo_error_code_t *velo__err)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    int64_t velo__v = 0;
    (void)velo_cgtensor_ok(velo_tensor_argmax(&velo__ra, &velo__v), velo__err);
    return velo__v;
}

/** `t.top_k(k)` — a NEW List[int] of the k largest elements' positions,
 * largest first; a k out of range faults. */
static inline velo_list_i64 *
velo_cgtensor_top_k(velo_arena_t *velo__arena, int32_t velo__dt,
                    const velo_cgarray *velo__a, int64_t velo__k,
                    velo_error_code_t *velo__err)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    velo_list_i64 *velo__l =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    velo_tensor_kern_t velo__st;
    if (velo__l == &velo_cg_oom_list) {
        return velo__l;
    }
    velo__st = velo_tensor_top_k_check(&velo__ra, velo__k);
    if (velo__st != VELO_TENSOR_KERN_OK) {
        (void)velo_cgtensor_ok(velo__st, velo__err);
        return velo__l;
    }
    if (velo__k > 0) {
        velo__l->velo__items = (int64_t *)velo_cgalloc(
            velo__arena, (size_t)velo__k * sizeof(int64_t));
        if (velo__l->velo__items == (int64_t *)0) {
            return &velo_cg_oom_list;
        }
    }
    velo__st = velo_tensor_top_k(&velo__ra, velo__k, velo__l->velo__items);
    if (!velo_cgtensor_ok(velo__st, velo__err)) {
        return velo__l;
    }
    velo__l->velo__len = velo__k;
    velo__l->velo__cap = velo__k;
    return velo__l;
}

/** `t.normalize(eps=e)` — a NEW block, each lane along the last axis divided
 * by its L2 norm (at least @p velo__eps). */
static inline velo_cgarray *
velo_cgtensor_normalize(velo_arena_t *velo__arena, int32_t velo__dt,
                        const velo_cgarray *velo__a, double velo__eps,
                        velo_error_code_t *velo__err)
{
    velo_cgarray *velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__a->velo__shape,
                         velo__a->velo__ndim, velo__err);
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(
            velo_tensor_normalize(&velo__ro, &velo__ra, velo__eps),
            velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** `t.sum()` on a float-format receiver. Allocates nothing and cannot fail. */
static inline double
velo_cgtensor_sum_f(int32_t velo__dt, const velo_cgarray *velo__a)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    return velo_tensor_sum_f(&velo__ra);
}

/** `t.sum()` on an integer-format receiver. */
static inline int64_t
velo_cgtensor_sum_i(int32_t velo__dt, const velo_cgarray *velo__a)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    return velo_tensor_sum_i(&velo__ra);
}

/** `t.mean()` — `sum()/count`, ONE division (classifier C5).
 * FLOAT-CLASS ONLY (the checker's own refusal, `check_tensor_kernel`).
 * Allocates nothing and cannot fail. */
static inline double
velo_cgtensor_mean_f(int32_t velo__dt, const velo_cgarray *velo__a)
{
    velo_tensor_ref_t velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    return velo_tensor_mean_f(&velo__ra);
}

/**
 * `t.sum(axis=k)` / `t.mean(axis=k)` — a NEW rank-1 block of the receiver's
 * own format (classifier C5). @p velo__axis is the RUN-TIME axis
 * value the program wrote: a compile-time literal out of range is refused by
 * the checker and never reaches here, but a non-literal `axis=` can, so an
 * out-of-range value here faults exactly as any other run-time shape
 * disagreement does (`velo_cgtensor_ok`). @p velo__mean is 1 for the `mean`
 * spelling (divide the reduced axis's accumulator by its extent once, before
 * the single narrowing store) and 0 for `sum` — the emitter passes a
 * literal, so the branch folds, the same economy every other flag parameter
 * in this file takes.
 */
static inline velo_cgarray *
velo_cgtensor_reduce_axis(velo_arena_t *velo__arena, int32_t velo__dt,
                          const velo_cgarray *velo__a, int64_t velo__axis,
                          int velo__mean, velo_error_code_t *velo__err)
{
    int64_t velo__shape[1];
    velo_cgarray *velo__o;
    velo_tensor_ref_t velo__ro;
    velo_tensor_ref_t velo__ra;
    if (velo__a->velo__ndim != 2 || (velo__axis != 0 && velo__axis != 1)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_TENSOR_SHAPE);
        return &velo_cg_oom_array;
    }
    velo__shape[0] =
        velo__axis == 0 ? velo__a->velo__shape[1] : velo__a->velo__shape[0];
    velo__o =
        velo_cgarray_new(velo__arena, velo__dt, velo__shape, 1, velo__err);
    if (velo__o->velo__data == (unsigned char *)0) {
        return velo__o;
    }
    velo__ro = velo_cgarray_ref(velo__o, velo__dt);
    velo__ra = velo_cgarray_ref(velo__a, velo__dt);
    if (!velo_cgtensor_ok(velo_tensor_reduce_axis(&velo__ro, &velo__ra,
                                                  velo__axis, velo__mean != 0),
                          velo__err)) {
        return &velo_cg_oom_array;
    }
    return velo__o;
}

/** Is @p velo__a laid out so that logical position `k` is at element offset
 * `off + k`? THE FUSION PASS'S RUN-TIME PRECONDITION (see the emitter): a fused
 * loop walks one flat index, which describes a view only when it is
 * contiguous, so a non-contiguous operand sends the statement down its unfused
 * arm. */
static inline bool
velo_cgtensor_flat(const velo_cgarray *velo__a)
{
    return velo_tensor_contiguous(velo__a->velo__shape, velo__a->velo__strides,
                                  (uint8_t)velo__a->velo__ndim);
}

/** Is @p velo__b flat AND the same shape as @p velo__a — the per-operand half
 * of the fusion condition. The shape test is what makes a fused statement safe
 * for two DYNAMIC `Array[T]` operands whose lengths the compiler could not
 * compare: a disagreement here sends the statement down its unfused arm, where
 * the kernel raises the positioned fault. */
static inline bool
velo_cgtensor_fuse_ok(const velo_cgarray *velo__a, const velo_cgarray *velo__b)
{
    if (!velo_cgtensor_flat(velo__b) ||
        velo__a->velo__ndim != velo__b->velo__ndim) {
        return false;
    }
    for (int64_t velo__i = 0; velo__i < velo__a->velo__ndim; velo__i++) {
        if (velo__a->velo__shape[velo__i] != velo__b->velo__shape[velo__i]) {
            return false;
        }
    }
    return true;
}

#endif /* VELO_LANG_CGARRAY_H */
