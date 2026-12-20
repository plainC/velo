/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file extern_ffi.h
 * @brief The bytecode VM's `@extern` C-FFI: call a C symbol via libffi.
 *
 * The C backend lowers an `@extern` call to a direct C call; the VM cannot —
 * the symbol exists only at C-compile time. So the VM calls it at RUN time
 * through libffi: it `dlopen`s the declared `lib` (a path, or one of the
 * logical aliases of velo_dynlib_lib_candidates), `dlsym`s the `name`, builds
 * a call interface from the declared boundary types, marshals the VM's argument
 * values into a C argument buffer, and `ffi_call`s. This keeps BOTH backends
 * running an extern program (real parity), not just the C one.
 *
 * All of it is isolated in extern_ffi.c so `<ffi.h>` reaches exactly one
 * translation unit. When libffi is absent (VELO_LANG_HAVE_FFI undefined), the
 * call path returns an "unsupported" error and the compiler refuses an extern
 * program up front — the C backend still lowers one, since codegen needs no
 * libffi.
 *
 * Boundary types (mirroring the checker's `check_extern_task`): a velo `int`
 * maps to `int64_t` and a velo `float` to `double`; the fixed-width names
 * `i8`..`i64` / `u8`..`u64` / `f32` / `f64` narrow/widen to their C width (velo
 * values stay int/float — the width lives only at the boundary); an opaque
 * `@extern` handle is a bare `void *`; a native `@extern` struct is passed BY
 * POINTER as a parameter (packed into a C-layout buffer, unpacked back after
 * the call) and may also be RETURNED BY VALUE (libffi returns it into a
 * C-layout buffer, unpacked into a fresh velo struct); a `None` return is
 * `void`; a `str` is a `const char *` (a param passes the velo string's
 * NUL-terminated bytes, borrowed; a return copies the C string into a pooled
 * velo string).
 */
#ifndef VELO_LANG_EXTERN_FFI_H
#define VELO_LANG_EXTERN_FFI_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/type.h"  /* velo_lang_type_kind_t (result tuple kinds) */
#include "velo/lang/value.h" /* velo_lang_value_t */
#include "velo/types.h"      /* velo_error_code_t */

struct velo_lang_struct_layout; /* velo/lang/struct.h: a VM struct layout */

struct velo_ast_node;
struct velo_lang_list_pool;
struct velo_lang_string_pool; /* string.h — a str return is pooled here */
struct velo_lang_struct_pool; /* struct.h — a struct-by-value return lives here
                               */

/** The most parameters an `@extern` function may take — the checker's task
 *  parameter cap (TC_MAX_PARAMS), so a validated extern fn always fits. */
#define VELO_EXTERN_MAX_PARAMS 16

/** How one `@extern` boundary value maps across the C ABI. A velo `int` reaches
 *  the boundary as `int64_t`; a fixed-width type narrows/widens to its C width
 *  (velo values stay int/float — the width lives only at the boundary). */
typedef enum {
    VELO_EXTERN_VOID = 0, /**< a `None` return (a `void` C function). */
    VELO_EXTERN_INT,      /**< a velo `int` — `int64_t` / `ffi_type_sint64`. */
    VELO_EXTERN_HANDLE,   /**< an opaque handle — `void *` / `ffi_type_pointer`.
                           */
    VELO_EXTERN_I8,       /**< `i8`  — `int8_t`. */
    VELO_EXTERN_I16,      /**< `i16` — `int16_t`. */
    VELO_EXTERN_I32,      /**< `i32` — `int32_t`. */
    VELO_EXTERN_I64,      /**< `i64` — `int64_t`. */
    VELO_EXTERN_U8,       /**< `u8`  — `uint8_t`. */
    VELO_EXTERN_U16,      /**< `u16` — `uint16_t`. */
    VELO_EXTERN_U32,      /**< `u32` — `uint32_t`. */
    VELO_EXTERN_U64,      /**< `u64` — `uint64_t`. */
    VELO_EXTERN_F32,      /**< `f32` — `float`. */
    VELO_EXTERN_F64,      /**< `f64` — `double`. */
    VELO_EXTERN_STRUCT_PTR, /**< a native `@extern` struct, passed BY POINTER
                               (`Struct *`): velo packs its fields into a
                               C-layout buffer, passes its address, and unpacks
                               the callee's writes back. Its layout is in the
                               param's velo_extern_struct_layout_t. */
    VELO_EXTERN_STRUCT_VAL, /**< a native `@extern` struct RETURNED BY VALUE
                               (`Struct`): libffi returns it into a C-layout
                               buffer (FFI_TYPE_STRUCT) that velo unpacks into a
                               fresh velo struct. Return only; its layout is in
                               the descriptor's ret_layout. */
    VELO_EXTERN_STR, /**< a velo `str` — `const char *` / `ffi_type_pointer`. As
                        a PARAM, velo passes the string's NUL-terminated bytes
                        (borrowed for the call; an embedded NUL truncates the C
                        view at the first `\0`, inherent to `const char *`). As
                        a RETURN, velo COPIES the returned C string into a
                        pooled velo string (the C side owns the pointer; velo
                        never frees it — a NULL return becomes ""). */
    VELO_EXTERN_BOOL, /**< a velo `bool` — an INT-WIDTH C boolean
                          (`int32_t` / `ffi_type_sint32`): gboolean, Win32
                          BOOL, and the classic int predicate are all
                          int-width, which is why this is the definition; a
                          rare true `_Bool` API is declared `u8` instead
                          (reading 4 bytes where the callee wrote 1 is
                          garbage). 0/1 out; the RETURN normalizes
                          `value != 0` into a velo bool. */
    /** `List[str]` PARAMETER (T-CAP b): crosses as a NULL-terminated
     * `char *[]` built by the marshaller from the list's strings —
     * borrowed bytes (the inline call is synchronous), array owned by
     * the callbuf. ARGUMENTS only; a returned array has no owner-side
     * answer. Runtime-dispatched kinds decline it (the borrow would
     * outlive the caller's pools — the free= borrow lesson). */
    VELO_EXTERN_STR_ARRAY,
    /** `List[u8]` PARAMETER (T-CAP c): a COUNTED byte array —
     * crosses as a freshly-built `uint8_t[]` (`guchar *`) the marshaller
     * OWNS and fills by VALUE (never a borrow, unlike VELO_EXTERN_STR_ARRAY's
     * element bytes: every byte is copied, so the buffer is self-contained).
     * ARGUMENTS only, paired 1:1 with a following VELO_EXTERN_ARRAY_LEN slot
     * — see that entry for how the two are marshalled together. The
     * checker (array_len=) admits exactly ONE such parameter per
     * declaration and only this element width; a wider element (i32/f64/…)
     * is a future capability, not a silent misbind. */
    VELO_EXTERN_U8_ARRAY,
    /** `Array[U8]` PARAMETER (G16 capability 2): a WRITABLE
     * counted byte buffer — the callee may read it AND write it, which is
     * the whole reason it exists and the one way it differs from
     * VELO_EXTERN_U8_ARRAY above. So it crosses as the array's OWN storage
     * by ADDRESS, never a copy: `SSL_read(buf, cap)` fills the caller's
     * buffer, and a marshaller that copied in would throw the bytes away on
     * return. An `Array` is already a flat, dtype-typed block (array.h), so
     * there is nothing to build — unlike a `List[u8]`, whose elements are
     * boxed int64 slots and must be packed.
     *
     * Paired 1:1 with a following VELO_EXTERN_ARRAY_LEN slot, exactly as
     * U8_ARRAY is, and admitted by the same `array_len=` rule (one counted
     * parameter per declaration). `U8` only in v1: `I8` is the obvious
     * sibling and has no consumer yet, and a wider element is a future
     * capability rather than a silent misbind — U8_ARRAY's own posture.
     *
     * A NON-CONTIGUOUS VIEW IS A FAULT ON BOTH BACKENDS, never a degrade. A
     * rank-1 `Array` slice may carry a stride (`b.slice[0, 8, 2]()`,
     * array.c's `strides[0] * step`), and what crosses here is a bare pointer
     * plus a length — a promise that those bytes are consecutive at that
     * address, which a strided view cannot keep. It degraded to a zero-length
     * buffer until the C15 review, and that was a SILENT WRONG ANSWER: "0
     * bytes moved" is indistinguishable from a peer that sent nothing. The VM
     * refuses it through `extern_marshal`'s ordinary bad-argument channel
     * (errbuf + a returned code, which vm.c turns into a task fault at the
     * call's own position); the C backend's wrapper latches the same code with
     * `velo_cgfault_code` and bails, and the statement's `velo_cgsite` gives
     * the same position. `str(Array[U8])` does the OPPOSITE with the same
     * predicate and COPIES through the strides — it is a read, so the correct
     * value exists there. @ref velo_tensor_ref_is_byte_block is the one
     * spelling of the rule, read by all four sites. */
    VELO_EXTERN_U8_BUF,
    /** The auto-computed LENGTH paired with an immediately PRECEDING
     * VELO_EXTERN_U8_ARRAY or VELO_EXTERN_U8_BUF parameter (T-CAP c,
     * `array_len=`): consumes NO
     * velo argument — its value is the array parameter's own list count,
     * the mirror of an `Out[T]` slot (which supplies its value FROM the
     * callee instead of TO it). Fixed at u64 width (`gsize`, the near-
     * universal GI array-length convention); a narrower C length type is
     * not modelled yet. Always immediately follows a VELO_EXTERN_U8_ARRAY
     * or VELO_EXTERN_U8_BUF entry in `param_kinds` — by construction (the
     * checker admits the pairing) and never any other way, so the marshaller
     * may read the preceding slot's remembered count unconditionally.
     *
     * The two backends spell this width DIFFERENTLY (review nit): the VM
     * marshals it as `ffi_type_uint64` (extern_ffi.c), while the C
     * backend's wrapper passes a plain `size_t` (codegen.c) — identical
     * on every LP64 target this project ships for, but not on an ILP32
     * one, where `gsize`/`size_t` narrows to 32 bits. Unify on an
     * explicit fixed width if an ILP32 target is ever added. */
    VELO_EXTERN_ARRAY_LEN,
    /** An `Emit[T]` callback slot (GI 7a, docs/gi-binder.md "callbacks
     * are channel sends"): ONE declared parameter standing for the C
     * `(func, user_data)` PAIR. The desc expands it to TWO C-argument
     * entries — EMIT_FN (the runtime stub, velo_chan_host_emit_stub)
     * consuming the one velo argument (a `(Chan[T], T)` pair), then
     * EMIT_ENV (the run-owned envelope built from it) consuming none.
     * Inline runtime only; the checker refuses it on a dispatch. */
    VELO_EXTERN_EMIT_FN,
    VELO_EXTERN_EMIT_ENV,
    /** An UNCOUNTED `Array[T]` parameter (4 (a)): any
     * numeric dtype, rank 1, crossing as the array's OWN storage BY ADDRESS
     * (`data + offset * elemsize`) -- one C slot, no length; the program
     * passes whatever count the C function wants (`cuMemcpyHtoD(dst, a,
     * 4 * n)`), so the C side reading or writing past the block is the same
     * contract any C pointer argument carries. BORROWED for the call: the
     * array is the caller's argument, alive until the call returns, and
     * nothing is copied in or out, so the callee's writes land in it. Inline
     * runtime only (the checker refuses a runtime= dispatch, U8_BUF's
     * reason). A non-contiguous view FAULTS on both backends,
     * U8_BUF's rule (velo_tensor_ref_is_flat_block). The COUNTED
     * `Array[U8]` + `array_len=` stays U8_BUF: with `array_len=` an
     * `Array[U8]` is counted, without it -- and for every other dtype -- it
     * is this. */
    VELO_EXTERN_ARRAY_PTR,
    VELO_EXTERN_LONG,  /**< `c_long`  -- C `long`: 8 bytes on LP64, 4 on Windows
                          (LLP64); `ffi_type_slong`. */
    VELO_EXTERN_ULONG, /**< `c_ulong` -- C `unsigned long`, same width rule. */
} velo_extern_ctype_t;

/** The most fields a native `@extern` struct passed by pointer may have. */
#define VELO_EXTERN_MAX_FIELDS 32

/** The C ABI layout of a native `@extern` struct: each field's boundary kind
 * and its byte offset, plus the total size — computed at compile time (natural
 *  alignment) so the VM can pack the velo struct into a matching C buffer. */
typedef struct {
    uint8_t nfields;
    uint16_t size; /**< total struct size in bytes (aligned). */
    uint8_t field_kinds[VELO_EXTERN_MAX_FIELDS];    /**< velo_extern_ctype_t. */
    uint16_t field_offsets[VELO_EXTERN_MAX_FIELDS]; /**< byte offset each. */
} velo_extern_struct_layout_t;

/** Sentinel: @p name is not a SCALAR boundary type (it may be an opaque handle,
 *  whose type is a struct name resolved elsewhere, or not a boundary type). */
#define VELO_EXTERN_NOT_SCALAR (-1)

/* Is @p ty the `Out[T]` annotation — an `@extern` parameter the C callee WRITES
 * THROUGH rather than reads (`sqlite3_open_v2`'s `sqlite3 **ppDb`)? Fills
 * @p inner with T, or NULL when the arity is not exactly one.
 *
 * THE ONE SPELLING of "is this parameter an out", and it has to be: the CHECKER
 * drops such a parameter from the velo-facing signature and appends its type to
 * the return tuple, the VM's descriptor builder gives it a scratch slot, and
 * the C backend's wrapper passes `&tmp` — three readers that must agree about
 * which positions are outs or the arguments silently shift by one. `Out[T]` in
 * the annotation IS the marker; there is no side table and no AST flag to keep
 * in sync with it.
 *
 * A NULL @p inner is the CHECKER's diagnostic to raise (`Out` with no argument,
 * or several). Both backends only ever see declarations that already passed it,
 * so they may treat a name match with a NULL inner as unreachable. */
bool velo_lang_extern_out_type(const struct velo_ast_node *ty,
                               const struct velo_ast_node **inner);

/** Is @p ty an `Emit[T]` annotation? Mirrors velo_lang_extern_out_type
 * (the one spelling every bind/classify site shares); @p inner receives
 * T's annotation node (NULL for a bare `Emit`). Unlike an out, an Emit
 * parameter CONSUMES one call-site argument — the (Chan[T], T) pair —
 * so the argument binder needs no Emit awareness at all. */
bool velo_lang_extern_emit_type(const struct velo_ast_node *ty,
                                const struct velo_ast_node **inner);

/** Is @p ty the `List[u8]` annotation (T-CAP c, the counted-array
 * capability — a "one string per declaration" `array_len=` pairs it to a
 * coupled length parameter, see meta.h)? Unlike Out[T]/Emit[T] above,
 * there is no `inner` to hand back: `u8` is a SPECIFIC required element
 * name (the one width admitted today), not an arbitrary T, so the shape
 * itself is the whole answer. THE ONE SPELLING, for the same reason those
 * two are: the checker (build_task_sig / check_extern_task), the VM's
 * descriptor builder (compiler.c), and the C backend's wrapper emitter
 * (codegen.c) must all agree on which parameter is the counted array or
 * the length auto-insertion drifts from what the checker validated. */
bool velo_lang_extern_u8_array_type(const struct velo_ast_node *ty);

/** Is @p ty the `Array[U8]` annotation (G16 capability 2 — a
 * WRITABLE counted byte buffer, paired to its length by the same
 * `array_len=` key a `List[u8]` uses)? The element name is specific for
 * the same reason velo_lang_extern_u8_array_type's is, and the EXTENT
 * must be absent: `Array[U8]` is the dynamic-length type every
 * `Array[U8, N]` already passes as (docs/lang/README.md's Array section),
 * so admitting only it keeps ONE spelling at the boundary while every
 * fixed-length buffer still crosses. THE ONE SPELLING, read by the
 * checker, the VM's descriptor builder and the C backend's wrapper
 * emitter alike. */
bool velo_lang_extern_u8_buf_type(const struct velo_ast_node *ty);

/** Is @p ty an `Array[<dtype>]` annotation -- one item, a dtype name (any
 * row of dtype.h's table), so rank 1 and dynamic length -- the
 * VELO_EXTERN_ARRAY_PTR shape? Fills @p dtype (a
 * velo_dtype_t) when non-NULL. `Array[U8]` matches too: the caller decides
 * counted (U8_BUF, with `array_len=`) vs uncounted. THE ONE SPELLING, read by
 * the checker, the extern plan and the C backend's wrapper. */
bool velo_lang_extern_array_ptr_type(const struct velo_ast_node *ty,
                                     int *dtype);

/** Per-RUN emit state (GI 7a): the lazily-minted chan host (queued on
 * the run's home scheduler, reclaimed by engine teardown's parked-task
 * sweep) and the run-owned envelopes (freed at ctx fini — strictly
 * after the program quit its loops, which is the documented contract:
 * an event source still firing past the run's end is the recorded
 * use-after-free hazard). */
typedef struct {
    void *host;  /**< velo_chan_host_t *, lazily minted; NULL = none. */
    int host_id; /**< its registry id (also the envelope sender id). */
    void **envs; /**< velo_chan_host_emit_t *, run-owned. */
    size_t nenvs;
    size_t envs_cap;
} velo_lang_emit_ctx_t;

/** Unregister the host (reclamation is the engine teardown's
 * parked-task sweep) and free the run's envelopes. NULL-safe,
 * idempotent. */
void velo_lang_emit_ctx_fini(velo_lang_emit_ctx_t *ctx);

/* Does @p decl (a body-less `@extern` task) declare any `Out[T]` parameter?
 * The whole-declaration form of @ref velo_lang_extern_out_type. The TWO
 * transitional refusal sites, named here so one grep finds both when the
 * emitter arm lands:
 *   - the C backend, in `program_is_native` (codegen.c), which refuses the
 *     DECLARATION — so a merely IMPORTED out-param binding makes the whole
 *     program non-native even with no call to it;
 *   - the bytecode VM, in `compile_bound_args` (compiler.c), which refuses at
 *     the CALL — keyed on the binder's NULL slot rather than on this
 *     predicate, so an UNCALLED declaration runs there.
 * The asymmetry is safe (a decline, never a divergence), but it means a stdlib
 * `.velo` module carrying such a binding would cost every importer its native
 * lowering. */
bool velo_lang_extern_decl_has_outs(const struct velo_ast_node *decl);

/**
 * @brief Classify a SCALAR `@extern` boundary type by its velo type NAME.
 *
 * Recognises `int` / `None` and the fixed-width names `i8`..`i64` / `u8`..`u64`
 * / `f32` / `f64`, returning the matching @ref velo_extern_ctype_t; returns
 * @ref VELO_EXTERN_NOT_SCALAR for anything else (an opaque handle's struct
 * name, or a non-boundary type). Shared by the checker (recognising a boundary
 * annotation) and the compiler (building the descriptor).
 */
int velo_lang_extern_scalar_ctype(const char *name, uint32_t len);

/** THE ANNOTATION -> ROW READER: the row annotation
 * @p ann names -- UNQUALIFIED only (a dotted `m.i32` is module m's type,
 * never a row), by its row NAME, or with @p aliases also an alias spelling
 * (`float`, `None`); @ref VELO_EXTERN_NOT_SCALAR otherwise (NULL too). Every
 * site that classifies a type ANNOTATION as a boundary row asks this (the
 * checker's spelling / fixed-width / constant-narrowing rules, the plan, the
 * struct layout model, native's field ctype), so none reads a dotted name's
 * member text as a width. */
int velo_lang_extern_ann_ctype(const struct velo_ast_node *ann, bool aliases);

/** Does @p ann name a FIXED-WIDTH row (`i8`..`u64`, `f32`, `f64`) --
 * unqualified, like @ref velo_lang_extern_ann_ctype? */
bool velo_lang_extern_ann_is_fixed_width(const struct velo_ast_node *ann);

/** Whether @p ct is a FLOAT boundary type (`f32`/`f64`) — its velo-facing type
 *  is `float`; every other scalar is velo `int`. */
bool velo_lang_extern_ctype_is_float(velo_extern_ctype_t ct);

/** Whether @p name is a FIXED-WIDTH type name (`i8`..`i64` / `u8`..`u64` /
 * `f32` / `f64`) — the boundary-ONLY names, EXCLUDING the plain `int` /
 * `float`. For rejecting a fixed-width type where it is not allowed (outside
 * an `@extern`). */
bool velo_lang_extern_is_fixed_width_name(const char *name, uint32_t len);

/** Compute @p layout's field offsets and total size from its already-filled
 *  @c nfields + @c field_kinds, using each field type's natural C alignment
 * (the default C struct layout for scalar fields). */
void velo_lang_extern_layout_finish(velo_extern_struct_layout_t *layout);

/** Fill @p layout with the MODELLED C layout of the native (transparent)
 *  `@extern` struct @p sdecl: each field's row in declaration order, then
 *  velo_lang_extern_layout_finish. The one model native's layout asserts
 * and its complex-result size gate read; the VM's
 *  descriptor builder computes the identical layout field by field. False
 *  (layout unspecified) when a field is not a scalar row or there are more
 *  than VELO_EXTERN_MAX_FIELDS. */
bool velo_lang_extern_struct_model(const struct velo_ast_node *sdecl,
                                   velo_extern_struct_layout_t *layout);

/* --- the scalar ROW TABLE's expansions (velo/lang/extern_abi.h). Each
 * answers from the one row list, for a ROW ctype; the shape answers are stated
 * per function. Shared by both backends and by the cross-check test
 * (tests/unit/test_lang_extern_abi.c), so they live outside the libffi gate.
 */

/** The C byte size of @p ct's row (its natural alignment in the VM's layout
 *  model too); 8 for a non-scalar shape (a pointer-sized slot: a view's `str`
 *  field, a handle). */
size_t velo_lang_extern_ctype_size(velo_extern_ctype_t ct);

/** The POSITIONS @p ct's row may cross at (VELO_EXTERN_POS_* bits, the row
 *  table's POS column, velo/lang/extern_abi.h); 0 for a non-scalar shape. The
 *  recorded extern plan (extern_plan.c) refuses a slot whose row does not
 *  admit its position. */
unsigned velo_lang_extern_ctype_positions(velo_extern_ctype_t ct);

/** The C type spelling native emits for @p ct's boundary value (`"int8_t"`);
 *  NULL for a non-scalar shape. */
const char *velo_lang_extern_ctype_c_name(velo_extern_ctype_t ct);

/** The VELO-FACING C type a scalar of @p ct is carried as in emitted C
 *  (`"int64_t"` / `"double"`); NULL for a non-scalar shape. */
const char *velo_lang_extern_ctype_velo_c_name(velo_extern_ctype_t ct);

/** Does a velo int @p v CHANGE when it crosses as @p ct's C type?
 *  True only for a fixed-width integer row whose C type does
 *  not hold @p v (`i8` and 300, `u32` and -1); the value the callee sees is
 *  then written to @p buf as decimal text (unsigned rows print unsigned).
 *  False for `int` / `i64`, a float or bool row and every shape. The
 *  checker's constant-narrowing warning reads it; both backends perform the
 *  same C conversion at run time. */
bool velo_lang_extern_int_wraps(velo_extern_ctype_t ct, int64_t v, char *buf,
                                size_t buf_len);

/** Pack velo value @p v into the C-layout bytes at @p dest per @p ct's row (an
 *  int narrows to the row's C type, a float to float/double, a bool to 0/1).
 *  A non-scalar shape writes @p v's int view as int64_t (no admitted path
 *  reaches that). @p dest needs no alignment. */
void velo_lang_extern_pack_scalar(void *dest, velo_extern_ctype_t ct,
                                  velo_lang_value_t v);

/** The inverse of velo_lang_extern_pack_scalar: read @p ct's C value at
 *  @p src and widen it to a velo int / float / bool (`!= 0`). A non-scalar
 *  shape reads an int64_t. */
velo_lang_value_t velo_lang_extern_unpack_scalar(const void *src,
                                                 velo_extern_ctype_t ct);

/** The byte size of the libffi type the VM binds @p ct with; 0 without
 *  libffi. Read by the cross-check test against the row's SIZE. */
size_t velo_lang_extern_ctype_ffi_size(velo_extern_ctype_t ct);

/** velo_lang_extern_desc_t::velo_args for a C parameter that consumes no
 * velo argument. */
#define VELO_EXTERN_NO_VELO_ARG 0xFFu

/** One `@extern` function's binding: the C symbol, the library to `dlopen`, and
 *  its boundary-type signature. Built at compile time from the declaration; the
 *  `dlopen` handle + resolved symbol + libffi call interface are cached lazily
 *  in @c cache on the first call (an opaque pointer, so `<ffi.h>` stays inside
 *  extern_ffi.c). */

typedef struct velo_lang_extern_desc {
    const struct velo_ast_node *decl; /**< the extern task decl (borrowed). */
    char *symbol;                     /**< the C symbol to dlsym (owned). */
    /** The library: a path, or a logical alias ("m"/"c") resolved through
     *  velo_dynlib_lib_candidates — NOT necessarily a filename (owned). */
    char *lib;
    /**< The C function's arity — every parameter the SYMBOL takes, outs
       included. NOT the number of velo arguments a call supplies: with
       `Out[T]` parameters the two differ by @c nouts, and conflating them is
       how three cleanup loops came to be bounded by the wrong one (they index
       arrays sized by THIS, walked with a count that is not). When a loop
       bound here is a claim about which list it walks, say which. */
    uint8_t nparams;
    uint8_t
        param_kinds[VELO_EXTERN_MAX_PARAMS]; /**< velo_extern_ctype_t each. */
    uint8_t ret_kind;                        /**< velo_extern_ctype_t. */
    /** For a VELO_EXTERN_STRUCT_PTR param, its C layout (owned); NULL
     * otherwise. */
    velo_extern_struct_layout_t *param_layout[VELO_EXTERN_MAX_PARAMS];
    /** For a VELO_EXTERN_STRUCT_VAL return, the returned struct's C layout
     * (owned) and its AST decl (borrowed — the value's type tag); NULL
     * otherwise. */
    velo_extern_struct_layout_t *ret_layout;
    const struct velo_ast_node *ret_sdecl;
    /** For a VELO_EXTERN_STRUCT_VAL return, the VM layout the returned velo
     * struct is stamped with (borrowed from the program's intern table,
     * velo_lang_program_t::layouts): the decl's non-generic
     * layout -- an `@extern` struct is never generic. NULL otherwise. */
    const struct velo_lang_struct_layout *ret_slayout;
    /** `Out[T]` parameters: bit p set = C parameter p is one the callee WRITES
     * THROUGH, so it consumes no velo argument and the call passes the address
     * of a scratch slot. @c out_kinds[p] is T's own boundary ctype — the width
     * the callee actually writes, which is NOT velo's int64_t.
     *
     * The C parameter list and the velo argument list therefore have DIFFERENT
     * lengths and must be walked with separate cursors; @c nparams stays the C
     * arity. The results come back alongside the C return in a tuple, in
     * declaration order, exactly as the checker rewrote the signature. */
    uint32_t out_mask;
    uint8_t out_kinds[VELO_EXTERN_MAX_PARAMS];
    /** Per C parameter: the velo argument it consumes, or
     * VELO_EXTERN_NO_VELO_ARG (an out, an EMIT_ENV, an ARRAY_LEN) -- the
     * recorded plan's @c velo_arg, copied. The ONE
     * velo-argument index the marshaller, its struct write-back and
     * velo_lang_extern_arg_kinds read: none of them keeps a second cursor
     * re-derived from the slot kinds. */
    uint8_t velo_args[VELO_EXTERN_MAX_PARAMS];
    uint8_t nouts;
    /** Emit pairs: each contributes ONE C-arg entry beyond its single
     * velo argument (the EMIT_ENV slot), so the velo-facing arity is
     * `nparams - nouts - nemits`. ONE field read by both arity sites
     * (the compiler's argc emission and the marshal's check) — a
     * re-derived count at either is the drift the Out comment above
     * already records. */
    uint8_t nemits;
    /** Counted-array pairs (T-CAP c, `array_len=`): each contributes ONE
     * C-arg entry (a VELO_EXTERN_ARRAY_LEN slot) beyond its single velo
     * argument (a VELO_EXTERN_U8_ARRAY slot) — exactly the shape `nemits`
     * already has, so the velo-facing arity is
     * `nparams - nouts - nemits - narraylens`. 0 or 1 in v1 (the checker
     * admits at most one counted-array parameter per declaration). ONE
     * field read by both arity sites (the compiler's argc emission and
     * the marshal's check), like `nemits`. */
    uint8_t narraylens;
    /** `free="..."` — the C symbol that releases a transfer-full str
     * result after the copy (owned; NULL = borrowed result, the
     * default). Resolved in extern_prepare through the DEFAULT
     * namespace first (so interposition applies, matching how the
     * native backend's linker resolves the same name), with the lib
     * handle as the fallback for a lib-private releaser. T-CAP (a). */
    char *free_symbol;
    /** Lazily-built {dlopen handle, fn ptr, ffi_cif}; NULL until the first
     *  call. ATOMIC: placed VM children on different cores
     *  may first-call the same binding at once, so the init publishes with
     *  a release CAS (the loser frees its own build) and every reader
     *  acquire-loads it — see velo_lang_extern_call. Freed by
     *  velo_lang_extern_desc_free. */
    _Atomic(void *) cache;
    /** The `runtime=` dispatch class (velo_lang_extern_runtime_t values;
     *  0 = INLINE, the calloc default). Recorded by the compiler from the
     *  meta layer; the VM's EXTERN_CALL opcode dispatches on it (S6b) and
     *  the C backend's gate declines non-INLINE until S7. */
    uint8_t runtime;
    /** `contained=True`: a World lets the call run; any other faults there
     *  (velo_lang_extern_world_refused). */
    bool contained;
    /** The per-position kinds of the result TUPLE an `Out[T]` binding
     *  returns (the C result, when not void, then each out in declaration
     *  order): what each position is stored by, filled at
     *  compile time by velo_lang_extern_result_kinds_finish and BORROWED by
     *  every tuple the call builds (velo_lang_list::kinds) -- the descriptor
     *  lives as long as the program. Unused (zero) without outs. */
    velo_lang_type_kind_t ret_tuple_kinds[VELO_EXTERN_MAX_PARAMS + 1];
} velo_lang_extern_desc_t;

/**
 * @brief The velo-facing ARGUMENT kinds of @p desc, into @p out (at most
 *        VELO_EXTERN_MAX_PARAMS): one per velo argument the call site
 *        pushes, in order -- the C parameters minus the outs, the Emit
 *        envelopes and the array lengths, each as the slot kind the velo
 *        value rides: an opaque handle is VELO_LT_HANDLE (its
 *        bare foreign pointer), a struct pointer VELO_LT_STRUCT,
 *        a str / bytes VELO_LT_STRING, a list VELO_LT_LIST, a float
 *        VELO_LT_FLOAT, a bool VELO_LT_BOOL, every integer width VELO_LT_INT.
 *        It MIRRORS the
 *        velo-argument walk extern_marshal makes (the same skip rule: outs,
 *        Emit envelopes, array lengths; extern_marshal keeps its own cursor
 *        pair), and is what the kind walker (vm_kinds.c) and the EXTERN_CALL
 *        arm read. Returns the count, which equals extern_marshal's velo
 *        arity (nparams - nouts - nemits - narraylens).
 */
size_t velo_lang_extern_arg_kinds(const velo_lang_extern_desc_t *desc,
                                  velo_lang_type_kind_t *out);

/** Fill @p desc's ret_tuple_kinds from its (already classified) @c ret_kind
 *  and @c out_kinds: each position's slot kind from the boundary ctype it is
 *  unpacked from -- an int width INT, f32/f64 FLOAT, bool BOOL, str STRING, a
 *  struct returned by value STRUCT, an opaque handle HANDLE (its bare
 *  foreign pointer). Called once by the compiler after the
 *  descriptor is classified. */
void velo_lang_extern_result_kinds_finish(velo_lang_extern_desc_t *desc);

/**
 * @brief Call the C function @p desc binds, with @p argc argument values.
 *
 * On the first call it `dlopen`s the library, resolves the symbol, and builds
 * the libffi call interface (all cached on @p desc). It then marshals @p args
 * into a C argument buffer per the boundary types and `ffi_call`s, writing the
 * result to @p out (a velo int, an opaque handle, a pooled string, a struct
 * unpacked into @p structpool, or None).
 *
 * REENTRANT ACROSS CORES (the multi-core runner the old
 * "NOT reentrant" note anticipated is `--cores N`, whose placed children may
 * first-call the same binding from two schedulers at once): the first-call
 * cache init publishes @c desc->cache with a release compare-and-swap and
 * every reader acquire-loads it, so two concurrent first calls both build,
 * one publishes, the other closes its own dlopen handle and frees its own
 * build, and neither ever sees a half-built cif. The descriptor's OTHER
 * fields are written once at compile time and read-only here.
 *
 * @param desc   The binding (its @c cache may be populated).
 * @param args   The @p argc argument values, in declaration order.
 * @param argc Argument count — the VELO arity, which is
 *             `desc->nparams - desc->nouts`: an `Out[T]` parameter is
 *             supplied by the CALLEE and consumes no argument.
 * @param out    Receives the marshalled return value.
 * @param strpool Pool that owns a `str` return's copied bytes (may be NULL only
 *                if the binding returns no string).
 * @param listpool Pool for the result TUPLE an `Out[T]` binding returns (the
 *                 VM represents a tuple as a list); unused without outs.
 * @param structpool Pool that owns a struct-by-value return (may be NULL only
 *                if the binding returns no struct).
 * @param errbuf Receives an error message on failure (may be NULL).
 * @param errcap Size of @p errbuf.
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_RUNTIME (the library or
 *         symbol could not be resolved) / @ref VELO_ERROR_LANG_UNSUPPORTED
 *         (libffi was not built in).
 */
velo_error_code_t velo_lang_extern_call(
    velo_lang_extern_desc_t *desc, const velo_lang_value_t *args, int argc,
    velo_lang_value_t *out, struct velo_lang_string_pool *strpool,
    struct velo_lang_struct_pool *structpool,
    struct velo_lang_list_pool *listpool, velo_lang_emit_ctx_t *emit,
    char *errbuf, size_t errcap);

/** Release @p desc's owned strings and its lazily-built cache (NULL-safe; the
 *  descriptor array itself is freed by the caller). */
void velo_lang_extern_desc_free(velo_lang_extern_desc_t *desc);

struct velo_future;

/** The dispatched extern job's task-type discriminator (ps/proc). */
#define VELO_EXTERN_JOB_TASK_TYPE 0x58 /* 'X' */

/**
 * @brief Dispatch a runtime= `@extern` call to a dedicated scheduler
 *        (scheduler-scale S6b).
 *
 * Marshals on the CALLING thread (the marshal reads VM pools, which are
 * single-threaded), acquires a dedicated scheduler from the extern pool
 * (an empty pool is a runtime ERROR naming --extern-schedulers — never
 * an inline fallback), and posts a job task whose tier thread runs ONLY
 * the raw ffi_call — and, for a complex call, the binding's first-call
 * library load and symbol lookup, so that blocking I/O never runs on the
 * caller's scheduler; a failed load comes back from
 * velo_lang_extern_dispatch_result. A noreturn call loads on the caller.
 *
 * runtime="complex": returns the job's completion future in @p
 * out_future and the opaque job in @p out_job; THE CALLER MUST PARK ON
 * THAT FUTURE BEFORE ANYTHING ELSE RUNS (the S6a keep-alive contract),
 * then consume with velo_lang_extern_dispatch_result. The job releases
 * its scheduler back to the pool BEFORE fulfilling.
 *
 * runtime="noreturn": fire-and-forget — *out_future is NULL, nothing to
 * park on, the call's velo value is None. The scheduler is marked
 * never-returning (the tier teardown skips joining its thread) and str
 * arguments are deep-copied (the mainloop borrows them forever).
 *
 * On ANY failure every acquired resource is unwound (the S6a
 * every-begin-matched contract) and @p errbuf names the reason.
 */
velo_error_code_t velo_lang_extern_dispatch(
    velo_lang_extern_desc_t *desc, const velo_lang_value_t *args, int argc,
    struct velo_lang_string_pool *strpool, struct velo_future **out_future,
    void **out_job, char *errbuf, size_t errcap);

/**
 * @brief Consume a dispatched job's result into a velo value.
 *
 * Call ONLY after the job's future reads ready (that acquire is what
 * publishes the tier thread's writes). Unmarshals on the calling thread
 * (pools again), releases the CALLER's future reference — passed in
 * explicitly as @p f (the VM holds it as vm->extern_future), because the
 * job's own j->f is nulled by the TIER thread after its fulfil and the
 * caller must never read a field that thread writes (review-measured: a
 * j->f read here lost the race on every dispatch and leaked the cell) —
 * and the job's creation reference.
 * @p args must be the SAME argument values the dispatch saw (the
 * struct-ptr write-back targets them — they are still on the VM's
 * operand stack across the park by construction).
 */
velo_error_code_t velo_lang_extern_dispatch_result(
    velo_lang_extern_desc_t *desc, void *jobp, struct velo_future *f,
    const velo_lang_value_t *args, velo_lang_value_t *out,
    struct velo_lang_string_pool *strpool,
    struct velo_lang_struct_pool *structpool,
    struct velo_lang_list_pool *listpool, char *errbuf, size_t errcap);

/**
 * @brief ABANDON a dispatched job's result without consuming it (R1).
 *
 * The bounded-block deadline path: the job CANNOT be cancelled — its
 * tier thread is inside the blocking C call — so the caller walks away
 * instead. Releases the caller's two references (@p f and the job's
 * creation reference); the job survives on its own future reference and
 * the queue's task reference, fulfils into a cell nobody reads, and
 * frees itself at SUCCESS. The callbuf's malloc'd parameter/return
 * buffers are LEAKED deliberately (nothing for a scalar-only signature
 * — the slots live inside the job and free with it): the tier thread
 * may still be reading them, and no one is left to free them after the
 * call — a bounded leak per abandon, the same posture as the shutdown
 * give-up edge. str arguments are safe
 * because a runtime= dispatch DEEP-COPIES them (they never borrow the
 * abandoning caller's pools).
 */
void velo_lang_extern_dispatch_abandon(void *jobp, struct velo_future *f);

#endif /* VELO_LANG_EXTERN_FFI_H */
