/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file extern_abi.h
 * @brief THE `@extern` scalar row table, read by BOTH backends
 *        (docs/extern-marshalling-design.md §3.1, DEC-569-1(a)).
 *
 * Before this table, what a fixed-width boundary type MEANS was written once
 * per consumer: the VM's libffi type, its byte size, its pack into a C-layout
 * buffer and its unpack back (extern_ffi.c, five switches, each with its own
 * `default:` arm), the native backend's C spelling and its velo-facing
 * `"double" : "int64_t"` ternaries (codegen_extern.c), and the name table.
 * Every one of those is now an EXPANSION of the one row list below, so a row
 * cannot be half-added and two consumers cannot disagree about a width.
 *
 * An X-macro rather than a `const` array: three consumers need
 * the C type as a TOKEN -- the VM's typed pack/unpack (`(C)v.as.i`, a
 * `C x; memcpy`), the native emitter's spelling (`#C`), and the cross-check
 * test (tests/unit/test_lang_extern_abi.c), which casts with it to compute
 * native's semantics independently of the VM path.
 *
 * Columns of VELO_EXTERN_SCALAR_ROWS(X):
 *   ID     the velo_extern_ctype_t suffix (`VELO_EXTERN_<ID>`)
 *   NAME   the velo annotation spelling (`"i8"`)
 *   C      the C type token the boundary value has in C (`int8_t`)
 *   FFI    the libffi type suffix (`ffi_type_<FFI>`)
 *   SIZE   the C byte size, which is also its natural alignment in the VM's
 *          layout model (velo_lang_extern_layout_finish). A LITERAL on
 *          purpose (the two `c_long` rows take the target ABI's, spelled by
 *          VELO_EXTERN_LONG_SIZE): the cross-check asserts sizeof(C) ==
 *          SIZE and the libffi type's size == SIZE, so a wrong row is a
 *          failing test, not a silently consistent table
 *   VK     the velo value kind it crosses as: INT (a velo int, narrowed /
 *          widened through C), FLOAT (a velo float), BOOL (a velo bool,
 *          0/1 in, `!= 0` out). It selects the pack / unpack / slot kind and
 *          the velo-facing C type (`int64_t` / `double`)
 *   FIXED  1 when NAME is a fixed-width spelling (`i8`..`f64`); `int` and
 *          `bool` are not
 *   POS    the POSITIONS the row may cross at (VELO_EXTERN_POS_* bits):
 *          `bool` is no `Out[T]` pointee and no
 *          struct field, a plain `int` no field. The recorded extern plan
 *          (extern_plan.c) checks every slot it classifies against it and
 *          refuses one it does not admit, and the checker's parameter /
 *          return / `Out[T]` / field rules read it too (typecheck_decl.c
 *          extern_scalar_spelled) -- one column, no
 *          second admission list
 *
 * The NON-scalar boundary kinds (HANDLE, STR, STR_ARRAY, U8_ARRAY, U8_BUF,
 * STRUCT_PTR, STRUCT_VAL, EMIT_FN/ENV, ARRAY_LEN, ARRAY_PTR, VOID) are SHAPES,
 * not rows:
 * a consumer that switches over velo_extern_ctype_t names each of them and
 * expands the rows for the scalar arms, with NO `default:` -- so a new
 * enumerator is a -Wswitch error in every consumer rather than a silent
 * fall into an int64 arm.
 *
 * Leaf header: no includes. A consumer brings its own <stdint.h> (for C)
 * and, for FFI, <ffi.h>.
 */
#ifndef VELO_LANG_EXTERN_ABI_H
#define VELO_LANG_EXTERN_ABI_H

/* The POSITIONS column's bits: where a row may cross. ARG a parameter, RET a
 * return, OUT the pointee of an `Out[T]` (the callee writes T into a slot
 * velo sizes for it), FIELD a member of a transparent `@extern` struct or a
 * view (its width names the C member's). */
#define VELO_EXTERN_POS_ARG 1u
#define VELO_EXTERN_POS_RET 2u
#define VELO_EXTERN_POS_OUT 4u
#define VELO_EXTERN_POS_FIELD 8u
/* A fixed-width row crosses everywhere. */
#define VELO_EXTERN_POS_ALL                                                    \
    (VELO_EXTERN_POS_ARG | VELO_EXTERN_POS_RET | VELO_EXTERN_POS_OUT |         \
     VELO_EXTERN_POS_FIELD)

/* The byte size of C `long` on the TARGET ABI: 4 on Windows
 * (LLP64), `__SIZEOF_LONG__` (8) on every LP64 target. The two `c_long` rows
 * below take it as their SIZE, so a declaration that names a `c_long` member
 * or parameter (`struct timespec`'s tv_nsec, `time_t`-ish APIs) is
 * written once and is the right width on each host; the cross-check holds it
 * to `sizeof(long)`. */
#if defined(_WIN32)
#define VELO_EXTERN_LONG_SIZE 4
#elif defined(__SIZEOF_LONG__)
#define VELO_EXTERN_LONG_SIZE __SIZEOF_LONG__
#else
#define VELO_EXTERN_LONG_SIZE 8
#endif

/* X(ID, NAME, C, FFI, SIZE, VK, FIXED, POS) */
#define VELO_EXTERN_SCALAR_ROWS(X)                                             \
    X(INT, "int", int64_t, sint64, 8, INT, 0,                                  \
      VELO_EXTERN_POS_ARG | VELO_EXTERN_POS_RET | VELO_EXTERN_POS_OUT)         \
    X(I8, "i8", int8_t, sint8, 1, INT, 1, VELO_EXTERN_POS_ALL)                 \
    X(I16, "i16", int16_t, sint16, 2, INT, 1, VELO_EXTERN_POS_ALL)             \
    X(I32, "i32", int32_t, sint32, 4, INT, 1, VELO_EXTERN_POS_ALL)             \
    X(I64, "i64", int64_t, sint64, 8, INT, 1, VELO_EXTERN_POS_ALL)             \
    X(U8, "u8", uint8_t, uint8, 1, INT, 1, VELO_EXTERN_POS_ALL)                \
    X(U16, "u16", uint16_t, uint16, 2, INT, 1, VELO_EXTERN_POS_ALL)            \
    X(U32, "u32", uint32_t, uint32, 4, INT, 1, VELO_EXTERN_POS_ALL)            \
    X(U64, "u64", uint64_t, uint64, 8, INT, 1, VELO_EXTERN_POS_ALL)            \
    X(LONG, "c_long", long, slong, VELO_EXTERN_LONG_SIZE, INT, 1,              \
      VELO_EXTERN_POS_ALL)                                                     \
    X(ULONG, "c_ulong", unsigned long, ulong, VELO_EXTERN_LONG_SIZE, INT, 1,   \
      VELO_EXTERN_POS_ALL)                                                     \
    X(F32, "f32", float, float, 4, FLOAT, 1, VELO_EXTERN_POS_ALL)              \
    X(F64, "f64", double, double, 8, FLOAT, 1, VELO_EXTERN_POS_ALL)            \
    X(BOOL, "bool", int32_t, sint32, 4, BOOL, 0,                               \
      VELO_EXTERN_POS_ARG | VELO_EXTERN_POS_RET)

/* Annotation spellings that are not a row's NAME: `float` is a velo float at
 * the boundary (a double), `None` is a void return. X(NAME, ID) */
#define VELO_EXTERN_NAME_ALIASES(X)                                            \
    X("float", F64)                                                            \
    X("None", VOID)

/* The non-scalar enumerators, for a consumer's explicit shape arms. Listed
 * here (not only in the enum) so a switch can spell "every shape" as one
 * expansion: X(ID) */
#define VELO_EXTERN_SHAPES(X)                                                  \
    X(VOID)                                                                    \
    X(HANDLE)                                                                  \
    X(STRUCT_PTR)                                                              \
    X(STRUCT_VAL)                                                              \
    X(STR)                                                                     \
    X(STR_ARRAY)                                                               \
    X(U8_ARRAY)                                                                \
    X(U8_BUF)                                                                  \
    X(ARRAY_LEN)                                                               \
    X(EMIT_FN)                                                                 \
    X(EMIT_ENV)                                                                \
    X(ARRAY_PTR)

/* Per value kind: the velo-facing C type a scalar is carried as in emitted
 * C (`VELO_EXTERN_VK_<VK>_VELO_C`). A bool crosses a wrapper as int64_t. */
#define VELO_EXTERN_VK_INT_VELO_C "int64_t"
#define VELO_EXTERN_VK_FLOAT_VELO_C "double"
#define VELO_EXTERN_VK_BOOL_VELO_C "int64_t"

/* Per value kind: 1 for an int row (the narrowing a constant can wrap). */
#define VELO_EXTERN_VK_INT_IS_INT 1
#define VELO_EXTERN_VK_FLOAT_IS_INT 0
#define VELO_EXTERN_VK_BOOL_IS_INT 0

/* Per value kind: 1 for a float row. */
#define VELO_EXTERN_VK_INT_IS_FLOAT 0
#define VELO_EXTERN_VK_FLOAT_IS_FLOAT 1
#define VELO_EXTERN_VK_BOOL_IS_FLOAT 0

#endif /* VELO_LANG_EXTERN_ABI_H */
