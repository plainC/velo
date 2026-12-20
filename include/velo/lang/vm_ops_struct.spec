/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_struct.spec
 * @brief VM opcode family "struct": Native-builtin calls, string literals, struct construction and field access, extern pointee reads.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg = offset<<16 | index<<8 | argc; pop argc, push
 * the native builtin's result (len/str/math/…). offset
 * indexes native_arg_kinds (the args' static kinds, so
 * the native reads a type not the tag, de-box A).
 * (argc -> 1) */
VELO_OP(CALL_NATIVE, VAR, 1, PACKED, "arg = offset<<16 | index<<8 | argc; pop argc, push the native builtin's result ...")

/* arg=string-literal index; push the chunk's interned
 * literal itself (no copy).               (0 -> 1) */
VELO_OP(MAKE_STRING, 0, 1, INDEX, "arg=string-literal index; push the chunk's interned literal itself (no copy, gitea #533 S4).")

/* arg=slayouts index (the ctor site's layout: its decl is the type
 * tag, its N=field count); pop N fields -> push a struct stamped
 * with it.                                     (N -> 1)
 */
VELO_OP(MAKE_STRUCT, VAR, 1, INDEX, "arg=slayouts index (the ctor site's layout; its N=field count); pop N fields -> push a struct stamped with it.")

/* arg=VELO_CONTAINER_ARG(field index, site kind); pop struct,
 * push field (Debug: the site kind is checked against the
 * object's layout).                            (1 -> 1) */
VELO_OP(GET_FIELD, 1, 1, PACKED, "arg=(field index, site kind); pop struct, push field.")

/* arg=VELO_CONTAINER_ARG(field index, site kind); pop value +
 * struct, store into the struct's field (mutates in place; Debug:
 * the site kind is checked against the object's layout). (2 -> 0) */
VELO_OP(SET_FIELD, 2, 0, PACKED, "arg=(field index, site kind); pop value + struct, store into the struct's field (mutates in place).")

/* arg = (byte offset << 8) | velo_extern_ctype_t:
 * pop an `@extern` handle, read the POINTEE's member
 * at the offset, push it widened to int/float/str (a
 * NULL C string reads as ""). A None/NULL handle
 * faults — there is no pointee to read.   (1 -> 1) */
VELO_OP(EXTERN_VIEW, 1, 1, PACKED, "arg = (byte offset << 8) | velo_extern_ctype_t: pop an `@extern` handle, read the POINTEE's ...")
