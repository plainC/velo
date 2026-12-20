/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgstruct.h
 * @brief THE ONE copy of a struct's DERIVED dunders -- `@derive[eq]`,
 *        `@derive[hash]`, `@derive[str]` -- that both backends call
 *        (docs/vm-native-structs-design.md §5.1 item 3).
 *
 * A derived dunder is STRUCTURAL: it walks the struct's fields in declaration
 * order and does the same thing to each. A struct value
 * has the same shape on both backends -- a record of 8-byte slots (an int,
 * the IEEE bits of a float, a pointer) with a sum/protocol field an inline
 * {int32 tag, pointer} pair -- described by a LAYOUT: the field count, a
 * static kind per field (velo/lang/type.h's velo_lang_type_kind_t) and a byte
 * offset per field. The emitted C spells its layout as a static table over
 * `offsetof(struct velo_user_<S>, f)`; the VM hands over its interned
 * velo_lang_struct_layout_t's vectors. The three routines below read a
 * struct through its layout alone, so the VM runs no synthesized method in a
 * sub-VM and the emitted C carries no body per struct.
 *
 * WHAT STAYS PER BACKEND is reached through an explicit @ref
 * velo_cgstruct_ops record (the cgkeyed.h shape): a FIELD whose own type
 * carries a dunder -- a struct field with a hand-written or derived
 * `__eq__`/`__str__`, an enum field with a string form -- is compared or
 * rendered by that dunder, which only the backend can call (the VM cannot
 * call emitted C, and emitted C cannot run bytecode); and an ENUM member's
 * integer, which the emitted C stores as a C `enum` of the compiler's width
 * (DEC-560-6 (a)) while the VM stores 8 bytes. A NULL callback is the VM's
 * default: the 8-byte slot. A callback that FAULTS (a hand-written field
 * dunder raising) returns false and the routine stops; the backend reads its
 * own fault latch afterwards, exactly as a keyed-ops callback reports
 * (nothing here decides what a failure means).
 *
 * THE RULES, each the one a synthesized method would spell:
 *
 *   __eq__   fields `and`-folded in order: an int/bool/char its slot, an
 *            enum its integer, a float IEEE `==` (NaN != NaN, -0.0 == 0.0), a
 *            str/bytes by content, a None field always equal, a struct field
 *            NONE-SAFE (both None equal, one None unequal, both present by
 *            the field type's own equality: its `__eq__` when it declares
 *            one, else identity), a sum/protocol field by IDENTITY of the
 *            cell's object (and its tag when present) -- the same test as
 *            `==` on two such values. Zero fields: equal.
 *   __hash__ `acc = 17; acc = acc * 31 + hash(field)` folded left to right
 *            over the hashable field kinds (int/bool/char/enum by
 *            velo_lang_hash_i64, str by velo_lang_hash_bytes), wrapping in
 *            64 bits as domain ints do. Zero fields: 17.
 *   __str__  `Name(f0, f1, ...)`: each field as `str(f)` renders it -- THE
 *            walker's top-level, unquoted form (velo/lang/render.h, the one
 *            copy of every scalar spelling) -- a struct field
 *            `None` or its own string form (the callback: `__str__`, derived
 *            or hand-written, else the opaque `#Name`), an enum field its
 *            string form or integer (the callback).
 *
 * The top-level NONE checks are the caller's: a method call on a None
 * receiver faults before the dunder runs (both backends), and a derived
 * `__eq__` whose `other` is None faults on its first field read as it always
 * did (the emitted shell latches it; the VM runs the synthesized body for
 * that one shape). Nothing in here faults on its own.
 *
 * Dialect: ISO C11 `static inline`, every identifier `velo__`-prefixed so the
 * header can sit inside an emitted unit; depends on the leaf headers
 * cgstr.h / int_ops.h / type.h / render.h only --
 * never cgrt.h (thread-local latches) and never value.h (the VM's tagged
 * slot), enforced by scripts/check-header-weight.sh.
 */
#ifndef VELO_LANG_CGSTRUCT_H
#define VELO_LANG_CGSTRUCT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h> /* realloc / free (velo_cgstruct_sb_grow_heap) */
#include <string.h>

#include "velo/lang/cgstr.h"   /* velo_cgstr + the span equality */
#include "velo/lang/int_ops.h" /* velo_lang_hash_i64 / _hash_bytes */
#include "velo/lang/render.h"  /* the walker + the sink */
#include "velo/lang/type.h"    /* velo_lang_type_kind_t (a field's kind) */

/** A struct's layout as the derived dunders read it: the field count, the
 *  static kind of each field and the byte offset of each field in the
 *  object. The emitted C defines one `static const` per struct over
 *  `offsetof`; the VM views its velo_lang_struct_layout_t through one. */
typedef struct velo_cgstruct_layout {
    const char *velo__name; /**< The struct's name as written (`Box`, not
                               an instantiation's mangling): `__str__`'s
                               `Name(` opener. */
    uint32_t velo__name_len;
    uint32_t velo__nfields;
    const velo_lang_type_kind_t *velo__kinds; /**< nfields: per field. */
    const uint32_t *velo__offsets;            /**< nfields: per field. */
} velo_cgstruct_layout;

/** The byte buffer a derived `__str__` renders into IS the one render sink
 *  (velo/lang/render.h): these names are the aliases the
 *  emitted shell (codegen_struct_keyed.c) and vm.c spell, kept so the generated
 *  text did not change when the sink moved -- never a second sink type. */
typedef velo_lang_render_sink_t velo_cgstruct_sb;
typedef velo_lang_render_grow_fn velo_cgstruct_grow_fn;

static inline void
velo_cgstruct_sb_init(velo_cgstruct_sb *velo__sb, velo_cgstruct_grow_fn velo__g,
                      void *velo__ctx)
{
    velo_lang_render_sink_init(velo__sb, velo__g, velo__ctx);
}

/** Append @p velo__n bytes of @p velo__p. Silent after an OOM (latched). */
static inline void
velo_cgstruct_sb_put(velo_cgstruct_sb *velo__sb, const char *velo__p,
                     size_t velo__n)
{
    velo_lang_sink_write(velo__sb, velo__p, velo__n);
}

/** The HEAP growth rule (the VM's), spelled explicitly: the sink's NULL
 *  default (realloc), freed by velo_cgstruct_sb_free_heap. The emitted C
 *  grows in its arena instead (velo_cgstruct_sb_grow_arena, cgobj.h). */
static inline void *
velo_cgstruct_sb_grow_heap(void *velo__ctx, void *velo__old,
                           size_t velo__oldcap, size_t velo__newcap)
{
    (void)velo__ctx;
    (void)velo__oldcap;
    return realloc(velo__old, velo__newcap);
}

static inline void
velo_cgstruct_sb_free_heap(velo_cgstruct_sb *velo__sb)
{
    velo_lang_render_sink_free_heap(velo__sb);
}

/** The per-backend half (see the file comment). Every callback receives the
 *  owning layout and the field index; @p velo__ctx is the backend's. */
typedef struct velo_cgstruct_ops {
    void *velo__ctx;
    /** STRUCT field @p i of @p a and @p b, both present: `a_i.__eq__(b_i)`
     *  by the field type's own equality -- its `__eq__` (hand-written or
     *  derived) when it declares one, else identity -- into @p *out. A SUM
     *  field: @p a and @p b are the two inline {tag, obj} cells, present,
     *  distinct and of one tag, compared by the sum's `==`. false = the
     *  dunder faulted (the backend latched it). NULL = identity. */
    bool (*velo__struct_eq)(void *velo__ctx, const velo_cgstruct_layout *l,
                            uint32_t velo__i, const void *velo__a,
                            const void *velo__b, bool *velo__out);
    /** ENUM field @p i of @p obj as its integer. NULL = the 8-byte slot. */
    int64_t (*velo__enum_i64)(void *velo__ctx, const velo_cgstruct_layout *l,
                              uint32_t velo__i, const void *velo__obj);
    /** STRUCT field @p i of @p obj (present), SUM field @p i (its cell's
     *  object present) or ENUM field @p i: its string form appended to @p sb
     *  -- the field type's (a sum: the held variant's) `__str__`
     *  (hand-written or derived), an enum's string form, else the opaque
     *  `#Name` / the integer. false = the dunder faulted. NULL = a struct or
     *  sum field renders `#struct`, an enum field its slot. */
    bool (*velo__field_str)(void *velo__ctx, const velo_cgstruct_layout *l,
                            uint32_t velo__i, const void *velo__obj,
                            velo_cgstruct_sb *velo__sb);
} velo_cgstruct_ops;

/* ---- what the routines carry ------------------------------------------ */

/** Whether a field of static kind @p velo__k is one the three routines
 *  read: the scalar codecs, str/bytes, None, a struct pointer, the VM's
 *  `@extern` handle slot (HANDLE, the bare pointer, compared by identity)
 *  and the {tag, obj} cells (a sum/protocol; ANY, an untyped
 *  layout's cell). A derived `__eq__` of a GENERIC struct instantiated
 *  at a container (`Box[List[int]]`: the per-clone check admits any
 *  value-comparable container) is NOT carried: both backends keep running
 *  the synthesized method for such a struct, so the one copy of "may the
 *  shared routine take this struct" is velo_cgstruct_layout_carried below,
 *  asked by every short-circuit (vm.c) and by the shell emitter
 *  (codegen_struct_keyed.c). */
static inline bool
velo_cgstruct_kind_carried(velo_lang_type_kind_t velo__k)
{
    switch (velo__k) {
    case VELO_LT_INT:
    case VELO_LT_BOOL:
    case VELO_LT_CHAR:
    case VELO_LT_ENUM:
    case VELO_LT_FLOAT:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_NONE:
    case VELO_LT_STRUCT:
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL:
    case VELO_LT_ANY:
    case VELO_LT_HANDLE:
        return true;
    default:
        return false;
    }
}

/** Whether every field of @p velo__l is carried (see above). */
static inline bool
velo_cgstruct_layout_carried(const velo_cgstruct_layout *velo__l)
{
    for (uint32_t velo__i = 0; velo__i < velo__l->velo__nfields; velo__i++) {
        if (!velo_cgstruct_kind_carried(velo__l->velo__kinds[velo__i])) {
            return false;
        }
    }
    return true;
}

/* ---- the slot reads (memcpy: an object may be a packed C record) ------- */

static inline int64_t
velo_cgstruct__i64(const void *velo__obj, uint32_t velo__off)
{
    int64_t velo__v;
    memcpy(&velo__v, (const char *)velo__obj + velo__off, sizeof velo__v);
    return velo__v;
}

static inline double
velo_cgstruct__f64(const void *velo__obj, uint32_t velo__off)
{
    double velo__v;
    memcpy(&velo__v, (const char *)velo__obj + velo__off, sizeof velo__v);
    return velo__v;
}

static inline const void *
velo_cgstruct__ptr(const void *velo__obj, uint32_t velo__off)
{
    const void *velo__p;
    memcpy((void *)&velo__p, (const char *)velo__obj + velo__off,
           sizeof velo__p);
    return velo__p;
}

/** A sum/protocol cell's object word (the second word of the inline pair --
 *  native's velo_cgproto.velo__obj, the VM's velo_lang_value_t.as). */
static inline const void *
velo_cgstruct__cell_obj(const void *velo__obj, uint32_t velo__off)
{
    return velo_cgstruct__ptr(velo__obj, velo__off + 8);
}

/** A sum/protocol cell's tag (the first word's int32: native's velo__tag,
 *  the VM's value kind). */
static inline int32_t
velo_cgstruct__cell_tag(const void *velo__obj, uint32_t velo__off)
{
    int32_t velo__t;
    memcpy(&velo__t, (const char *)velo__obj + velo__off, sizeof velo__t);
    return velo__t;
}

static inline int64_t
velo_cgstruct__enum(const velo_cgstruct_layout *velo__l, const void *velo__obj,
                    uint32_t velo__i, const velo_cgstruct_ops *velo__ops)
{
    return velo__ops->velo__enum_i64 != NULL
               ? velo__ops->velo__enum_i64(velo__ops->velo__ctx, velo__l,
                                           velo__i, velo__obj)
               : velo_cgstruct__i64(velo__obj, velo__l->velo__offsets[velo__i]);
}

/* ---- the three routines ------------------------------------------------ */

/** `@derive[eq]`: @p velo__a == @p velo__b structurally (both present; the
 *  file comment has the per-kind rule). A faulting field dunder stops the
 *  walk and the result is false; the backend reads its own latch. */
static inline bool
velo_cgstruct_derived_eq(const velo_cgstruct_layout *velo__l,
                         const void *velo__a, const void *velo__b,
                         const velo_cgstruct_ops *velo__ops)
{
    for (uint32_t velo__i = 0; velo__i < velo__l->velo__nfields; velo__i++) {
        const uint32_t velo__off = velo__l->velo__offsets[velo__i];
        switch (velo__l->velo__kinds[velo__i]) {
        case VELO_LT_INT:
        case VELO_LT_BOOL:
        case VELO_LT_CHAR:
        case VELO_LT_HANDLE:
            /* A HANDLE is the VM's slot kind for an `@extern` handle field
             * (a bare foreign pointer, slot.h): identity, the
             * pointer's bits -- what the emitted C's bare pointer member
             * compares under the STRUCT arm below. */
            if (velo_cgstruct__i64(velo__a, velo__off) !=
                velo_cgstruct__i64(velo__b, velo__off)) {
                return false;
            }
            break;
        case VELO_LT_ENUM:
            if (velo_cgstruct__enum(velo__l, velo__a, velo__i, velo__ops) !=
                velo_cgstruct__enum(velo__l, velo__b, velo__i, velo__ops)) {
                return false;
            }
            break;
        case VELO_LT_FLOAT:
            /* IEEE `==`: NaN is unequal to itself, -0.0 equals 0.0 -- the
             * compare the `==` operator makes on both backends. */
            if (!(velo_cgstruct__f64(velo__a, velo__off) ==
                  velo_cgstruct__f64(velo__b, velo__off))) {
                return false;
            }
            break;
        case VELO_LT_STRING:
        case VELO_LT_BYTES: {
            const velo_cgstr *velo__x =
                (const velo_cgstr *)velo_cgstruct__ptr(velo__a, velo__off);
            const velo_cgstr *velo__y =
                (const velo_cgstr *)velo_cgstruct__ptr(velo__b, velo__off);
            if (velo__x == velo__y) {
                break;
            }
            if (velo__x == NULL || velo__y == NULL ||
                !velo_cgstr_span_eq(velo__x->velo__bytes, velo__x->velo__len,
                                    velo__y->velo__bytes, velo__y->velo__len)) {
                return false;
            }
            break;
        }
        case VELO_LT_NONE:
            break;
        case VELO_LT_STRUCT: {
            const void *velo__x = velo_cgstruct__ptr(velo__a, velo__off);
            const void *velo__y = velo_cgstruct__ptr(velo__b, velo__off);
            /* The None-safe dispatch `(x == None) == (y == None) and (x ==
             * None or x.__eq__(y))` the checker spells at every struct `==`:
             * two Nones are equal, one None is not, both present ask the
             * field type's own equality. */
            if ((velo__x == NULL) != (velo__y == NULL)) {
                return false;
            }
            if (velo__x == NULL) {
                break;
            }
            bool velo__r = velo__x == velo__y;
            if (velo__ops->velo__struct_eq != NULL &&
                !velo__ops->velo__struct_eq(velo__ops->velo__ctx, velo__l,
                                            velo__i, velo__x, velo__y,
                                            &velo__r)) {
                return false; /* the field's dunder faulted */
            }
            if (!velo__r) {
                return false;
            }
            break;
        }
        case VELO_LT_SUM: {
            /* Identical cells are equal; otherwise two present objects of
             * one variant ask the sum's own equality, which the backend
             * answers (its variants' `__eq__` when the sum's `==` is
             * structural, else identity: unequal). */
            const void *velo__x = velo_cgstruct__cell_obj(velo__a, velo__off);
            const void *velo__y = velo_cgstruct__cell_obj(velo__b, velo__off);
            bool velo__same_tag = velo_cgstruct__cell_tag(velo__a, velo__off) ==
                                  velo_cgstruct__cell_tag(velo__b, velo__off);
            if (velo__x == velo__y && (velo__x == NULL || velo__same_tag)) {
                break;
            }
            if (velo__x == NULL || velo__y == NULL || !velo__same_tag) {
                return false;
            }
            bool velo__r = false;
            if (velo__ops->velo__struct_eq != NULL &&
                !velo__ops->velo__struct_eq(
                    velo__ops->velo__ctx, velo__l, velo__i,
                    (const char *)velo__a + velo__off,
                    (const char *)velo__b + velo__off, &velo__r)) {
                return false; /* the variant's dunder faulted */
            }
            if (!velo__r) {
                return false;
            }
            break;
        }
        case VELO_LT_PROTOCOL:
        case VELO_LT_ANY: {
            /* Reference identity of the cell's object; the tag only when
             * there is one (a widened None keeps its variant's tag, so two
             * Nones may differ in tag -- the emitted velo_cgproto_ident_eq
             * rule, which the VM's EQ_REF agrees with). ANY is an
             * untyped layout's cell (an `@extern` handle field is
             * VELO_LT_HANDLE the identity arm above). */
            const void *velo__x = velo_cgstruct__cell_obj(velo__a, velo__off);
            const void *velo__y = velo_cgstruct__cell_obj(velo__b, velo__off);
            if (velo__x != velo__y) {
                return false;
            }
            if (velo__x != NULL &&
                velo_cgstruct__cell_tag(velo__a, velo__off) !=
                    velo_cgstruct__cell_tag(velo__b, velo__off)) {
                return false;
            }
            break;
        }
        default:
            /* Not a carried kind: the caller asked velo_cgstruct_layout_carried
             * first, so unreachable. Unequal, never a read. */
            return false;
        }
    }
    return true;
}

/** `@derive[hash]`: the structural hash of @p velo__obj (present). */
static inline int64_t
velo_cgstruct_derived_hash(const velo_cgstruct_layout *velo__l,
                           const void *velo__obj,
                           const velo_cgstruct_ops *velo__ops)
{
    uint64_t velo__acc = 17;
    for (uint32_t velo__i = 0; velo__i < velo__l->velo__nfields; velo__i++) {
        const uint32_t velo__off = velo__l->velo__offsets[velo__i];
        uint64_t velo__h = 0;
        switch (velo__l->velo__kinds[velo__i]) {
        case VELO_LT_INT:
        case VELO_LT_BOOL:
        case VELO_LT_CHAR:
            velo__h = (uint64_t)velo_lang_hash_i64(
                velo_cgstruct__i64(velo__obj, velo__off));
            break;
        case VELO_LT_ENUM:
            velo__h = (uint64_t)velo_lang_hash_i64(
                velo_cgstruct__enum(velo__l, velo__obj, velo__i, velo__ops));
            break;
        case VELO_LT_STRING:
        case VELO_LT_BYTES: {
            const velo_cgstr *velo__s =
                (const velo_cgstr *)velo_cgstruct__ptr(velo__obj, velo__off);
            if (velo__s != NULL) {
                velo__h = (uint64_t)velo_lang_hash_bytes(
                    velo__s->velo__bytes, (size_t)velo__s->velo__len);
            }
            break;
        }
        default:
            /* Not a carried kind (the caller asked velo_cgstruct_layout_carried
             * first): unreachable; contributes nothing. */
            break;
        }
        /* The synthesized `acc * 31 + hash(self.f)`: domain ints wrap. */
        velo__acc = velo__acc * 31u + velo__h;
    }
    return (int64_t)velo__acc;
}

/** `@derive[str]`: `Name(f0, f1, ...)` of @p velo__obj (present) appended to
 *  @p velo__sb. false = a field's dunder faulted (the backend latched it);
 *  an OOM is the buffer's @c velo__oom, read by the caller.
 *
 *  Each field renders through THE walker (velo/lang/render.h):
 * `velo_lang_render_slot(sb, NULL, {kind}, slot, false)` -- `str(f)`
 *  semantics, top-level and unquoted -- so `Name(`, `, ` and `)` are this
 *  routine's only own spelling. A STRUCT, SUM or ENUM field whose string
 *  form the backend must run goes through @c velo__field_str (the backend's
 *  half); with no callback a struct or sum field is opaque (`#struct`, the
 *  walker's nameless form) and an enum field its integer through the
 *  width-correct @c velo__enum_i64 read. */
static inline bool
velo_cgstruct_derived_str(const velo_cgstruct_layout *velo__l,
                          const void *velo__obj,
                          const velo_cgstruct_ops *velo__ops,
                          velo_cgstruct_sb *velo__sb)
{
    velo_cgstruct_sb_put(velo__sb, velo__l->velo__name,
                         velo__l->velo__name_len);
    velo_cgstruct_sb_put(velo__sb, "(", 1);
    for (uint32_t velo__i = 0; velo__i < velo__l->velo__nfields; velo__i++) {
        const uint32_t velo__off = velo__l->velo__offsets[velo__i];
        velo_lang_render_desc_t velo__fd;
        memset(&velo__fd, 0, sizeof velo__fd);
        velo__fd.velo__kind = velo__l->velo__kinds[velo__i];
        if (velo__i > 0) {
            velo_cgstruct_sb_put(velo__sb, ", ", 2);
        }
        switch (velo__fd.velo__kind) {
        case VELO_LT_STRUCT:
            if (velo_cgstruct__ptr(velo__obj, velo__off) != NULL &&
                velo__ops->velo__field_str != NULL) {
                if (!velo__ops->velo__field_str(velo__ops->velo__ctx, velo__l,
                                                velo__i, velo__obj, velo__sb)) {
                    return false; /* the field's __str__ faulted */
                }
                break;
            }
            /* None, or no backend: the walker's None / opaque form. */
            velo_lang_render_slot(velo__sb, NULL, &velo__fd,
                                  velo_cgstruct__i64(velo__obj, velo__off),
                                  false);
            break;
        case VELO_LT_ENUM:
            if (velo__ops->velo__field_str != NULL) {
                if (!velo__ops->velo__field_str(velo__ops->velo__ctx, velo__l,
                                                velo__i, velo__obj, velo__sb)) {
                    return false; /* the enum's string form faulted */
                }
                break;
            }
            velo_lang_render_slot(
                velo__sb, NULL, &velo__fd,
                velo_cgstruct__enum(velo__l, velo__obj, velo__i, velo__ops),
                false);
            break;
        case VELO_LT_SUM:
            if (velo_cgstruct__cell_obj(velo__obj, velo__off) != NULL &&
                velo__ops->velo__field_str != NULL) {
                if (!velo__ops->velo__field_str(velo__ops->velo__ctx, velo__l,
                                                velo__i, velo__obj, velo__sb)) {
                    return false; /* the variant's __str__ faulted */
                }
                break;
            }
            /* None, or no backend: the walker's None / opaque form. */
            velo_lang_render_slot(
                velo__sb, NULL, &velo__fd,
                (int64_t)(uintptr_t)((const char *)velo__obj + velo__off),
                false);
            break;
        case VELO_LT_PROTOCOL:
        case VELO_LT_ANY:
            /* An inline {tag, obj} cell: the walker takes its address. */
            velo_lang_render_slot(
                velo__sb, NULL, &velo__fd,
                (int64_t)(uintptr_t)((const char *)velo__obj + velo__off),
                false);
            break;
        case VELO_LT_STRING:
        case VELO_LT_BYTES:
            /* Only a `str | None` field holds NULL: its None. */
            if (velo_cgstruct__ptr(velo__obj, velo__off) == NULL) {
                velo_cgstruct_sb_put(velo__sb, "None", 4);
                break;
            }
            velo_lang_render_slot(velo__sb, NULL, &velo__fd,
                                  velo_cgstruct__i64(velo__obj, velo__off),
                                  false);
            break;
        default:
            /* Every scalar, None: the 8-byte slot. */
            velo_lang_render_slot(velo__sb, NULL, &velo__fd,
                                  velo_cgstruct__i64(velo__obj, velo__off),
                                  false);
            break;
        }
    }
    velo_cgstruct_sb_put(velo__sb, ")", 1);
    return true;
}

#endif /* VELO_LANG_CGSTRUCT_H */
