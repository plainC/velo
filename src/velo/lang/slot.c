/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file slot.c
 * @brief The VM's value slot codec (see slot.h): the bare-vs-cell predicate,
 *        the admissibility column, and both halves of the encoding, together.
 */

#include "velo/lang/slot.h"

#include <stdint.h>
#ifndef NDEBUG
#include <stdio.h>  /* the Debug-only admissibility check's report */
#include <stdlib.h> /* abort */
#endif

#include "velo/arena.h" /* velo_arena_alloc_aligned (a cell) */
#include "velo/lang/ast.h" /* an extern decl's flag (velo_lang_slot_kind_of_type) */
#include "velo/lang/cgkeyed.h" /* the float slot rule (velo_cg_f64_to_slot) */
#include "velo/lang/cgstr.h"   /* velo_cgstr (a str slot's pointee) */
#include "velo/lang/string.h"  /* velo_lang_string_body / _of_body */
#include "velo/macros.h"       /* VELO_STATIC_ASSERT_GLOBAL */
#include "velo/text_out.h"

bool
velo_lang_slot_is_cell(velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_BOOL:
    case VELO_LT_FLOAT:
    case VELO_LT_NONE:
    case VELO_LT_STRUCT:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_CHAN:
    case VELO_LT_RANGE:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_FUNC:
    case VELO_LT_ARRAY:
    case VELO_LT_FUTURE:
    case VELO_LT_HANDLE:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        return false;
    default: /* SUM, PROTOCOL, ERRUNION, OPTIONAL, ANY, VAR */
        return true;
    }
}

velo_lang_type_kind_t
velo_lang_slot_kind_of_type(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return VELO_LT_ANY;
    }
    if (velo_lang_type_is_extern_handle(t)) {
        return VELO_LT_HANDLE; /* the bare foreign pointer */
    }
    return t->kind;
}

bool
velo_lang_type_is_extern_handle(const velo_lang_type_t *t)
{
    return t != NULL && t->kind == VELO_LT_STRUCT && t->sdecl != NULL &&
           t->sdecl->flag;
}

bool
velo_lang_slot_bare_tag(velo_lang_type_kind_t stamp,
                        velo_lang_value_kind_t *out)
{
    velo_lang_value_kind_t tag;
    switch (stamp) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        tag = VELO_LANG_INT;
        break;
    case VELO_LT_BOOL:
        tag = VELO_LANG_BOOL;
        break;
    case VELO_LT_FLOAT:
        tag = VELO_LANG_FLOAT;
        break;
    case VELO_LT_NONE:
        tag = VELO_LANG_NONE;
        break;
    case VELO_LT_STRUCT:
        tag = VELO_LANG_STRUCT;
        break;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        tag = VELO_LANG_STRING;
        break;
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
        tag = VELO_LANG_LIST;
        break;
    case VELO_LT_DICT:
        tag = VELO_LANG_DICT;
        break;
    case VELO_LT_SET:
        tag = VELO_LANG_SET;
        break;
    case VELO_LT_CHAN:
        tag = VELO_LANG_CHAN;
        break;
    case VELO_LT_RANGE:
        tag = VELO_LANG_RANGE;
        break;
    case VELO_LT_FILE:
        tag = VELO_LANG_FILE;
        break;
    case VELO_LT_SOCKET:
        tag = VELO_LANG_SOCKET;
        break;
    case VELO_LT_FUNC:
        tag = VELO_LANG_FUNC;
        break;
    case VELO_LT_ARRAY:
        tag = VELO_LANG_ARRAY;
        break;
    case VELO_LT_FUTURE:
        tag = VELO_LANG_FUTURE;
        break;
    case VELO_LT_HANDLE:
    case VELO_LT_SHARED_DICT: /* an opaque handle the VM reads only through */
    case VELO_LT_SHARED_SET:  /* shared_coll.h: no tag of its own */
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        tag = VELO_LANG_EXTERN;
        break;
    default: /* a CELL kind: SUM, PROTOCOL, ERRUNION, ANY, VAR */
        return false;
    }
    if (out != NULL) {
        *out = tag;
    }
    return true;
}

bool
velo_lang_slot_admits(velo_lang_type_kind_t stamp, velo_lang_value_kind_t tag)
{
    velo_lang_value_kind_t bare;
    if (!velo_lang_slot_bare_tag(stamp, &bare)) {
        return true; /* a CELL kind: the cell carries the tag */
    }
    /* A STRUCT stamp also admits NONE: a nullable struct's None; so does a
     * HANDLE stamp: a NULL foreign pointer IS None (`h == None`),
     * the zero slot either way. */
    return tag == bare ||
           ((stamp == VELO_LT_STRUCT || stamp == VELO_LT_HANDLE) &&
            tag == VELO_LANG_NONE);
}

bool
velo_lang_slot_admits_zero(velo_lang_type_kind_t stamp,
                           velo_lang_value_kind_t tag)
{
    velo_lang_value_kind_t bare;
    if (velo_lang_slot_admits(stamp, tag)) {
        return true;
    }
    return tag == VELO_LANG_NONE && velo_lang_slot_bare_tag(stamp, &bare) &&
           velo_lang_slot_bare_admits_none(bare);
}

bool
velo_lang_slot_bare_admits_none(velo_lang_value_kind_t bare)
{
    /* Every POINTER kind: the ZERO SLOT every pointer kind loads back as
     * None (slot.h: "SLOT 0 LOADS AS None for every POINTER kind") -- a
     * nullable struct's None, and what a value-less `mut x: T` declaration
     * stores before its first assignment. The store side of that load rule,
     * so the two halves agree. */
    return bare != VELO_LANG_INT && bare != VELO_LANG_FLOAT &&
           bare != VELO_LANG_BOOL && bare != VELO_LANG_NONE;
}

/* The bare arm of the load, shared by the pointer-cell and inline-cell
 * entry points: @p slot decoded by the STATIC kind @p kind (never a cell
 * kind here). */
static velo_lang_value_t
slot_load_bare(int64_t slot, velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        return velo_lang_int(slot);
    case VELO_LT_BOOL:
        return velo_lang_bool(slot != 0);
    case VELO_LT_FLOAT:
        return velo_lang_float(velo_cg_slot_to_f64(slot));
    default:
        break; /* a pointer kind: below */
    }
    void *p = (void *)(uintptr_t)slot;
    if (p == NULL) {
        /* An unwritten pointer slot, or a nullable struct's None. A dict
         * never exposes one of a non-struct kind (every store is admitted,
         * velo_lang_slot_admits); a list's pre-sized body could (no producer
         * lets a program reach one). */
        return velo_lang_none();
    }
    switch (kind) {
    case VELO_LT_STRUCT:
        return velo_lang_struct_value((struct velo_lang_struct *)p);
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        /* A str slot holds the string's embedded velo_cgstr, the layout a
         * native slot holds: back to the outer object. */
        return velo_lang_string_value(
            velo_lang_string_of_body((velo_cgstr *)p));
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
        return velo_lang_list_value((struct velo_lang_list *)p);
    case VELO_LT_DICT:
        return velo_lang_dict_value((struct velo_lang_dict *)p);
    case VELO_LT_SET:
        return velo_lang_set_value((struct velo_lang_set *)p);
    case VELO_LT_CHAN:
        return velo_lang_chan_value((struct velo_chan *)p);
    case VELO_LT_RANGE:
        return velo_lang_range_value((struct velo_lang_range *)p);
    case VELO_LT_FILE:
        return velo_lang_file_value((struct velo_lang_file *)p);
    case VELO_LT_SOCKET:
        return velo_lang_socket_value((struct velo_lang_socket *)p);
    case VELO_LT_FUNC:
        return velo_lang_closure_value((struct velo_lang_closure *)p);
    case VELO_LT_ARRAY:
        return velo_lang_array_value((struct velo_lang_array *)p);
    case VELO_LT_FUTURE:
        return velo_lang_future_value((struct velo_future *)p);
    case VELO_LT_HANDLE:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        /* An `@extern` handle: the foreign pointer itself, UNMANAGED (the NULL
         * one takes the None arm above); a shared collection's handle, which
         * its minting pool owns. */
        return velo_lang_extern_value(p);
    default: /* VELO_LT_NONE */
        return velo_lang_none();
    }
}

#ifndef NDEBUG
/* A bare entry point handed a CELL kind: the caller dropped a tag on the
 * floor (the bare view has none to carry). */
static void
slot_bare_only(velo_lang_type_kind_t kind, const char *who)
{
    if (velo_lang_slot_is_cell(kind)) {
        velo_text_printf(
            stderr,
            "velo: internal error: %s called with CELL kind %d (a cell is "
            "a velo_lang_cell_t; gitea #72 S5)\n",
            who, (int)kind);
        abort();
    }
}
#else
#define slot_bare_only(kind, who) ((void)(kind))
#endif

velo_lang_value_t
velo_lang_slot_value(int64_t slot, velo_lang_type_kind_t kind)
{
    slot_bare_only(kind, "velo_lang_slot_value");
    return slot_load_bare(slot, kind);
}

/* A cell is the {tag, obj} pair itself (inline: at a struct field's or a
 * stack pair's 8-aligned offset, DEC-560-3 (a); minted: the
 * cell a container slot points at); the all-zero pair a fresh body holds IS
 * None, so an inline load needs no NULL arm. */
VELO_STATIC_ASSERT_GLOBAL(_Alignof(velo_lang_cell_t) <= _Alignof(int64_t),
                          inline_cell_needs_more_than_slot_alignment);
VELO_STATIC_ASSERT_GLOBAL(VELO_LANG_NONE == 0, zeroed_inline_cell_is_not_none);
VELO_STATIC_ASSERT_GLOBAL(sizeof(velo_lang_cell_t) == 2 * sizeof(int64_t),
                          a_cell_is_not_two_slots);

velo_lang_cell_t
velo_lang_cell_load(int64_t slot)
{
    /* An unwritten cell slot is None (native's NULL velo_cgproto). */
    return slot == 0 ? velo_lang_cell_none()
                     : *(const velo_lang_cell_t *)(uintptr_t)slot;
}

velo_lang_cell_t
velo_lang_cell_load_inline(const int64_t *at)
{
    return *(const velo_lang_cell_t *)at;
}

/* The bare arm of the store: @p value's payload read by the STATIC kind
 * @p kind (never a cell kind here). */
static int64_t
slot_store_bare(velo_lang_type_kind_t kind, velo_lang_value_t value)
{
    switch (kind) {
    case VELO_LT_FLOAT:
        /* The checker widens an int flowing into a float slot at the node
         * (mark_widen: a literal value, a `d[k] =`, a comprehension value, a
         * `**kwargs: float` element), so a float-kind value's payload is
         * .as.f -- the typed-float-op contract (compiler.c's node_is_float),
         * which rendering reads the same way. The int arm of a conditional
         * joining to float (`1 if c else 2.5`) is widened too
         * (cond_expr_join). Pinned by
         * test_dict_float_values_are_their_bits and the dict_value_slots
         * parity case. */
        return velo_cg_f64_to_slot(value.as.f);
    case VELO_LT_NONE:
        return 0;
    case VELO_LT_BOOL:
        /* velo_lang_bool writes only the union's bool byte. */
        return value.as.b ? 1 : 0;
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        return value.as.i;
    case VELO_LT_STRUCT:
        /* The pointer; a None value is velo_lang_none()'s zero payload, so a
         * nullable struct value stores 0 = None. */
        return (int64_t)(uintptr_t)value.as.strct;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        /* The string's embedded velo_cgstr: a VM str slot and a native one
         * hold the same pointee (DEC-533-1 (a)). The load
         * half recovers the outer object (velo_lang_string_of_body). */
        return (int64_t)(uintptr_t)velo_lang_string_body(value.as.str);
    case VELO_LT_HANDLE:
        /* The foreign pointer; NULL = None = 0. */
        return (int64_t)(uintptr_t)value.as.handle;
    default:
        /* Every other bare kind is a heap object: its pointer. The union's
         * pointer members share one 8-byte representation, read through the
         * common object prefix (value.h's `obj`) -- a future/chan is a core
         * object, not a velo_lang_obj_header, but only its ADDRESS is taken
         * here, never a field. */
        return (int64_t)(uintptr_t)value.as.obj;
    }
}

int64_t
velo_lang_slot_of(velo_lang_type_kind_t kind, velo_lang_value_t value)
{
    slot_bare_only(kind, "velo_lang_slot_of");
    return slot_store_bare(kind, value);
}

bool
velo_lang_cell_store(velo_arena_t *cells, velo_lang_cell_t c, int64_t *out)
{
    velo_lang_cell_t *cell = velo_arena_alloc_aligned(
        cells, sizeof *cell, _Alignof(velo_lang_cell_t));
    if (cell == NULL) {
        return false;
    }
    *cell = c; /* the {tag, obj} pair, copied whole */
    *out = (int64_t)(uintptr_t)cell;
    return true;
}

void
velo_lang_cell_store_inline(int64_t *at, velo_lang_cell_t c)
{
    *(velo_lang_cell_t *)at = c; /* the pair, overwritten whole */
}

/* Whether a value of BARE kind @p kind is a pointer (its NULL is None). */
static bool
slot_kind_is_pointer(velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_BOOL:
    case VELO_LT_FLOAT:
    case VELO_LT_NONE:
        return false;
    default:
        return true;
    }
}

velo_lang_cell_t
velo_lang_cell_of(velo_lang_type_kind_t kind, velo_lang_value_t value)
{
    slot_bare_only(kind, "velo_lang_cell_of");
    velo_lang_value_kind_t tag = VELO_LANG_NONE;
    if (!velo_lang_slot_bare_tag(kind, &tag) ||
        (slot_kind_is_pointer(kind) && value.as.obj == NULL)) {
        /* A NULL pointer is None (the zero slot every pointer kind loads
         * back as None, DEC-72-S4-4); a kind with no bare tag is None too
         * (velo_lang_slot_bare_tag answers every bare kind). */
        return velo_lang_cell_none();
    }
    /* Rebuild through the codec so the payload is exactly what a slot of
     * this kind decodes to (a bool's other bytes zero, a str's object). */
    velo_lang_value_t v = slot_load_bare(slot_store_bare(kind, value), kind);
    return velo_lang_cell_make(tag, v);
}

velo_lang_cell_t
velo_lang_cell_of_slot(int64_t slot, velo_lang_type_kind_t kind)
{
    if (velo_lang_slot_is_cell(kind)) {
        return velo_lang_cell_load(slot);
    }
    return velo_lang_cell_of(kind, slot_load_bare(slot, kind));
}

int64_t
velo_lang_cell_narrow_slot(velo_lang_cell_t c, velo_lang_type_kind_t kind)
{
    slot_bare_only(kind, "velo_lang_cell_narrow_slot");
    switch (kind) {
    case VELO_LT_FLOAT:
        return velo_cg_f64_to_slot(c.as.f);
    case VELO_LT_BOOL:
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        /* The one tag read of a narrow: a bool keeps its payload in `as.b`,
         * an int in `as.i`, and the int-like pair crosses either way through
         * the checker's int-like admission (an int-tagged 0/1 at a bool
         * site, a bool at an int site). */
        return VELO_LANG_CELL_TAG_READ(c) == VELO_LANG_BOOL ? (c.as.b ? 1 : 0)
                                                            : c.as.i;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return (int64_t)(uintptr_t)velo_lang_string_body(c.as.str);
    case VELO_LT_NONE:
        return 0;
    default: /* every pointer kind: the object word */
        return (int64_t)(uintptr_t)c.as.obj;
    }
}

velo_lang_cell_t
velo_lang_cell_load_as(const int64_t *at, velo_lang_type_kind_t kind)
{
    return velo_lang_slot_is_cell(kind) ? velo_lang_cell_load_inline(at)
                                        : velo_lang_cell_of_slot(*at, kind);
}

void
velo_lang_cell_store_as(int64_t *at, velo_lang_type_kind_t kind,
                        velo_lang_cell_t c)
{
    if (velo_lang_slot_is_cell(kind)) {
        velo_lang_cell_store_inline(at, c);
        return;
    }
#ifndef NDEBUG
    /* A bare slot is read back by its kind: a payload the kind does not
     * admit would be garbage there (DEC-412-S3-5; the zero slot too). */
    velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(c);
    if (!velo_lang_slot_admits_zero(kind, tag)) {
        velo_text_printf(
            stderr,
            "velo: internal error: a slot of kind %d stored a cell tagged "
            "%d (gitea #72 S5)\n",
            (int)kind, (int)tag);
        abort();
    }
#endif
    *at = velo_lang_cell_narrow_slot(c, kind);
}
