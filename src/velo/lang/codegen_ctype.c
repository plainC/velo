/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's static-type -> ctype mapping: ctype_of_type/ctype_of
 * (a checked node's or annotation's `cg_ctype_t`, resolving a generic type
 * variable through tsubst_resolve), the per-ctype scalar/slot predicates
 * (ct_is_scalar/_int_like/_cgproto/_native/_ptr, ct_slot_takes_none/
 * _storable/_cell, ct_dict_key_ok), the per-ctype C spellings (ct_cname's
 * type token, ct_zero's zero-value literal), and the two annotation
 * readers (annotation_struct/_ctype) every param/field/return-type site
 * goes through. One ctype per AST node, decided once here; every emitter
 * elsewhere reads it rather than re-deriving it. */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/type.h"

/* A LEAF element of a tuple container position: an int-like / float / bool /
 * enum / str / bytes value, whose container copy, compare and render are the
 * shared runtime's fixed helpers. */
static bool
tuple_container_leaf_ok(const struct velo_lang_type *t)
{
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_CHAR:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_ENUM:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return true;
    default:
        return false;
    }
}

/* An ELEMENT / VALUE a tuple container position holds IN-TASK: a leaf, a plain
 * struct, or a heterogeneous tuple of leaves. The struct must be non-generic
 * and not an `@extern` handle -- the position's buffered name token
 * (tup_container_token_buf) has no bounded suffix machinery for a generic
 * instantiation, and a tuple that NAMES the struct must be nameable for every
 * shape the ctype admits. NOT a copy capability: the shape's `_copy` has no
 * per-element mint for a struct / tuple element, so
 * tuple_container_position_leaf_only gates every crossing and deep copy
 * (tup_pos_copies). */
static bool
tuple_container_elem_ok(const struct velo_lang_type *t)
{
    if (tuple_container_leaf_ok(t)) {
        return true;
    }
    if (t == NULL) {
        return false;
    }
    if (t->kind == VELO_LT_STRUCT) {
        return t->sdecl != NULL && !t->sdecl->flag &&
               !struct_decl_is_generic(t->sdecl);
    }
    if (t->kind == VELO_LT_TUPLE && t->elem == NULL && t->elems != NULL &&
        t->nelems > 0) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (!tuple_container_leaf_ok(tsubst_resolve(t->elems[i]))) {
                return false;
            }
        }
        return true;
    }
    return false;
}

/* Is @p e a container kind that may NEST as a tuple container position's
 * element: a List, a Dict, or a UNIFORM tuple (a List at run time)? Read by
 * tuple_container_position_ok and tuple_container_position_leaf_only, so the
 * admission and the copy subset recurse over the same kinds. */
static bool
tuple_nested_container_kind(const struct velo_lang_type *e)
{
    return e != NULL && (e->kind == VELO_LT_LIST || e->kind == VELO_LT_DICT ||
                         (e->kind == VELO_LT_TUPLE && e->elem != NULL));
}

/* @ref tuple_container_position_ok (codegen_types_internal.h). */
bool
tuple_container_position_ok(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    const struct velo_lang_type *e = tsubst_resolve(t->elem);
    switch (t->kind) {
    case VELO_LT_LIST:
    case VELO_LT_SET:
        break;
    case VELO_LT_TUPLE:
        /* A UNIFORM tuple (`elem` set) is a velo_list_i64 at run time, so it
         * rides a position exactly as a List does; immutability makes the
         * record's shared pointer unobservable. A heterogeneous one is a
         * by-value CT_TUPLE position instead, never this arm. */
        if (e == NULL) {
            return false;
        }
        break;
    case VELO_LT_DICT:
        if (!tuple_container_leaf_ok(tsubst_resolve(t->key)) ||
            tsubst_resolve(t->key)->kind == VELO_LT_FLOAT) {
            return false;
        }
        break;
    default:
        return false;
    }
    if (tuple_container_elem_ok(e)) {
        return true;
    }
    /* A nested container element (`Dict[str, List[int]]`, `List[Tuple[int,
     * int]]`): the same rule one level down. A Set never nests (its element
     * must be hashable). */
    return t->kind != VELO_LT_SET && tuple_nested_container_kind(e) &&
           tuple_container_position_ok(e);
}

/* @ref tuple_container_position_leaf_only (codegen_types_internal.h). */
bool
tuple_container_position_leaf_only(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (!tuple_container_position_ok(t)) {
        return false;
    }
    const struct velo_lang_type *e = tsubst_resolve(t->elem);
    return tuple_container_leaf_ok(e) ||
           (tuple_nested_container_kind(e) &&
            tuple_container_position_leaf_only(e));
}

/* A checked node's C type, from its recorded static type (node->rtype). Works
 * on an expression node and, equally, on a VELO_AST_TYPE annotation node (the
 * checker records the resolved type on both). A type variable resolves through
 * the active generic substitution (tsubst_resolve). */
cg_ctype_t
ctype_of_type(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return CT_OTHER;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    /* A char is a code point, int-represented — it lowers as an int64 (so
     * comparison / slot storage / the C type are the int path), sharing the INT
     * arm. Only char() (validate) and str(char) (UTF-8 encode) special-case it,
     * by the AST call kind and the arg's rtype respectively. */
    case VELO_LT_CHAR:
        return CT_INT;
    case VELO_LT_FLOAT:
        return CT_FLOAT;
    case VELO_LT_BOOL:
        return CT_BOOL;
    case VELO_LT_STRUCT:
        return CT_STRUCT;
    case VELO_LT_PROTOCOL:
        /* A protocol value is a {tag, obj} fat pointer (velo_cgproto); a method
         * call on it dispatches on the tag. */
        return CT_PROTOCOL;
    case VELO_LT_FILE:
        /* A File handle — the core velo_lang_file (open()/stdin()), by pointer.
         */
        return CT_FILE;
    case VELO_LT_SOCKET:
        /* A Socket — a velo_lang_socket (listen/connect/accept), by pointer. */
        return CT_SOCKET;
    case VELO_LT_CHAN:
        /* A Chan[int] — a velo_chan (send/recv conduit), by pointer. */
        return CT_CHAN;
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
        return CT_SHARED;
    case VELO_LT_SERVED_DICT:
        return CT_SERVED;
    case VELO_LT_ARRAY: {
        /* `Array[F32, 8]` — a velo_cgarray (cgarray.h), by pointer. The dtype
         * and the length are read off the recorded TYPE at each use site, not
         * off the ctype: every Array is one C type, which is what keeps a
         * program using six formats from minting six specializations of an
         * identical definition.
         *
         * THE T4b BELT, and this is the C backend's ONE entry to an array
         * type — every gate, emitter, mangler and type-namer asks here. A
         * SYMBOLIC extent is a dimension variable, which
         * monomorphization erases: `subst_tparams` splices each instantiation's
         * folded literal over the IDENT naming it, so a CLONE's shape is
         * constants. One reaching here means the front end handed a backend a
         * signature it should have cloned away — a compiler bug, not a program
         * error — and the emitters would otherwise write `-2` as a length.
         *
         * ASSERT FIRST ON A SAVED PREDICATE, THEN DECLINE, which is the shape
         * the park-count guard had to learn: written the other way round the
         * decline satisfies the assert's own condition and the assert is dead.
         * Release degrades to CT_OTHER, which every array site treats as "not
         * native" and declines on — conservative, never wrong output. */
        const bool symbolic = velo_lang_type_has_dim_var(t);
        assert(!symbolic && "a symbolic dimension reached the C backend");
        return symbolic ? CT_OTHER : CT_ARRAY;
    }
    case VELO_LT_LIST: {
        /* A List whose element is slot-storable (int/bool/enum directly, a
         * by-pointer native type as its pointer, or a float bit-reinterpreted
         * into the slot) lowers to the shared velo_list_i64 storage; a boxed
         * element stays boxed. The element resolves through the substitution
         * for a List[T]. */
        cg_ctype_t et = ctype_of_type(tsubst_resolve(t->elem));
        return ct_slot_storable(et) ? CT_LIST_I64 : CT_OTHER;
    }
    case VELO_LT_TUPLE: {
        /* A UNIFORM tuple (the checker left `elem` set) is runtime-identical
         * to a list and shares its lowering. A HETEROGENEOUS one (`elem`
         * NULL, positions in `elems`) mints the per-shape by-value CT_TUPLE
         * when every position is itself representable by value — a scalar,
         * an enum, a str, a STRUCT (a pointer, the same size class as the str
         * position beside it), or a sum/protocol (`ct_is_cgproto` — a by-value
         * `velo_cgproto` pair, LG-S5: it rides the position exactly as a
         * struct does). An opaque `@extern` handle rides here too, being a
         * struct — though a FOREIGN pointer, never arena-minted. Anything
         * else stays boxed. A leaf-element CONTAINER position is
         * one container pointer the record shares; see its case label below.
         * A TUPLE position (a nested tuple) is
         * a by-value member of the outer's C struct: its typedef is
         * collected first (collect_tuple_shape is post-order), its `_copy`
         * deep-copies through the inner shape's own, its render descriptor
         * recurses (render.h's position reader hands the inline record's
         * address); its `_eq` calls the inner shape's (tuple_position_eq_ok).
         *
         * A struct OR cgproto position lowers on the SYNC axes only, and that
         * split is enforced elsewhere rather than here — deliberately,
         * because it is not a property of the type. The SAME-TASK typedef
         * itself (this shape's `velo_cgtup<n>_...` struct) DOES emit for a
         * cgproto position, via emit_ct_token's own `p_<Name>` token — an
         * injective per-declaration name, not a shared one (a shared "proto"
         * token collapsed two structurally distinct shapes, e.g.
         * Tuple[Shape, int] and Tuple[Pet, int], onto one conflicting C name;
         * LG-S5 review finding). Every CROSSING axis, by contrast,
         * names the shape through the BUFFERED namer (tup_cname_buf ->
         * ct_token_buf, which tokenizes neither a struct nor a cgproto), so a
         * spawn argument, an awaited result, a channel element, a generator
         * yield and `print` each DECLINE on their own with a named reason (a
         * list/dict slot streams the name and needs no buffer). MEASURED over
         * those axes and the sync ones: each is either parity-clean or a named
         * decline. What is missing for the crossings is a struct/cgproto token
         * plus a deep copy of that position in the per-shape _copy — a later
         * slice.
         *
         * `==` is a third answer, in neither list: the CHECKER refuses it for
         * a struct position on both backends, so it never reaches a gate. The
         * backend keeps its own guard anyway (tuple_position_eq_ok) because
         * that checker rule is slated to change.
         *
         * One axis is neither, and it is worth naming because a claim of
         * total coverage here would be wrong: a tuple as a GENERIC's type
         * ARGUMENT. Two shapes through one generic would collide on a single
         * mangled name and emit C that does not compile, with no struct
         * position involved. arg_differs and mangle_ctype_walk both carry a
         * per-shape arm, which makes this axis safe rather than merely
         * unprobed. */
        if (t->elem != NULL) {
            cg_ctype_t et = ctype_of_type(tsubst_resolve(t->elem));
            return ct_slot_storable(et) ? CT_LIST_I64 : CT_OTHER;
        }
        if (t->elems == NULL || t->nelems == 0) {
            return CT_OTHER; /* degraded/untyped tuple */
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            cg_ctype_t pct = ctype_of_type(tsubst_resolve(t->elems[i]));
            /* A WHITELIST, deliberately (the tuple_position_eq_ok shape): the
             * CT_SUM/CT_PROTOCOL labels are ct_is_cgproto's own two arms
             * spelled out rather than folded behind the predicate, so this
             * switch still reads as "these kinds and no others" at a glance.
             */
            switch (pct) {
            case CT_INT:
            case CT_FLOAT:
            case CT_BOOL:
            case CT_ENUM:
            case CT_STRING:
            case CT_STRUCT:
            case CT_SUM:
            case CT_PROTOCOL:
            /* A function value: one record pointer by value, the CT_STRUCT
             * position's size class. */
            case CT_FUNC:
            case CT_TUPLE:
            /* A by-value `T | None`: its `velo_cgopt_*` record by value. */
            case CT_OPTIONAL:
            /* A handle (ct_is_handle): one pool-owned pointer, copied by
             * value; a spawn result or channel element holding one is refused
             * by the checker, an await result by tuple_crosses_boundary_ok,
             * and a sync call's result is its caller's (the callee mints into
             * the caller's pool, task_borrows_caller_chans), so no copy
             * outlives the pool that owns it. */
            case CT_CHAN:
            case CT_SHARED:
            case CT_SERVED:
                break;
            /* A CONTAINER position: one `velo_list_i64 *` /
             * `velo_cgdict[_ii] *` by value, the CT_STRING position's size
             * class. The tuple record SHARES the container exactly as the
             * VM's tuple holds a reference to it (`t = (xs, 1);
             * xs.append(2)` shows through `t[0]` on both backends); only a
             * crossing deep-copies it (the shape's `_copy`). Admitted only
             * for the containers tuple_container_position_ok names (leaf,
             * plain-struct or leaf-tuple elements; only the leaf-only ones
             * copy, tuple_container_position_leaf_only), so every such
             * position has an injective buffered token
             * (tup_container_token_buf). */
            case CT_LIST_I64:
            case CT_SET_I64:
            case CT_SET_STR:
            case CT_DICT_SI:
            case CT_DICT_II:
                if (!tuple_container_position_ok(tsubst_resolve(t->elems[i]))) {
                    return CT_OTHER;
                }
                break;
            default:
                return CT_OTHER; /* a position this slice cannot flatten */
            }
        }
        return CT_TUPLE;
    }
    case VELO_LT_STRING:
    /* bytes shares the str REPRESENTATION: the same
     * arena `velo_cgstr *`, the same concat/eq/len/cmp/hash/slice helpers.
     * Only the sites about TEXT semantics read the recorded kind, through
     * the ONE predicate @ref type_is_bytes (its doxygen is the reader
     * census) — every representation site stays keyed on this ctype. */
    case VELO_LT_BYTES:
        return CT_STRING;
    case VELO_LT_ENUM:
        return CT_ENUM;
    case VELO_LT_ERRUNION: {
        /* Native iff the OK half is a by-value-representable native type
         * this slice supports; the error half is always cgproto-able (error
         * structs are plain structs). Most admitted ok halves are a scalar
         * or ONE POINTER; CT_SUM/CT_PROTOCOL (two words) and CT_TUPLE (its
         * own per-shape, possibly-multi-word struct) are the exceptions —
         * nothing here needs a deep copy to sit inside the union BY VALUE
         * regardless of width. */
        /* `None ! E`: no ok VALUE, so the record's ok member
         * is a unit byte (eu_ok_is_none's census). Asked by the TYPE, not
         * the ctype: a None type has no ctype of its own (CT_OTHER, which
         * every value position refuses), and widening that to CT_VOID for
         * this one arm would admit None values everywhere else. */
        if (eu_ok_is_none(t)) {
            return CT_ERRUNION;
        }
        cg_ctype_t okct = ctype_of_type(t->elem);
        switch (okct) {
        case CT_INT:
        case CT_FLOAT:
        case CT_BOOL:
        case CT_ENUM:
        case CT_STRING:
        case CT_STRUCT:
        case CT_FILE:   /* `File ! IoError` — the fallible open */
        case CT_SOCKET: /* `Socket ! IoError` — fallible connect/listen */
        /* `List[T] ! E` — a FALLIBLE GENERATOR's declared return type
         * (`-> yields T ! E` records `List[T] ! E`), so admitting it is what
         * lets the eager COLLECTING form of one have a C return type at all
         * (FALLIBLE-GEN slice 2b). A CT_LIST_I64 ok half is a
         * `velo_list_i64 *` — one pointer, the same size class as the CT_
         * STRING arm above it, and the list itself is arena-owned exactly as
         * it is outside a union. The widening is not generator-specific:
         * an ordinary `-> List[int] ! E` gains it too, and is pinned. */
        case CT_LIST_I64:
        /* `Dict[K, V] ! E` / `Set[T] ! E`: one container pointer
         * (container_c_type), the CT_LIST_I64 size class. A crossing re-mints
         * it as the bare container result does (eu_ok_container_copies). */
        case CT_DICT_SI:
        case CT_DICT_II:
        case CT_DICT_STRUCT:
        case CT_SET_I64:
        case CT_SET_STR:
        case CT_SET_STRUCT:
        /* `T ! E` where T is a bare sum/protocol (found
         * dogfooding `json` v2's `parse(text: str) -> Json ! JsonError`): a
         * CT_SUM/CT_PROTOCOL ok half is a by-value `velo_cgproto {tag, obj}`
         * pair — the SAME "scalar or one pointer" size class as CT_STRUCT
         * (one pointer) and CT_LIST_I64 (one pointer) above, just two words
         * instead of one, and the naming/typedef-body machinery already
         * supports it as an eu ok half: `emit_ct_token`'s CT_SUM/CT_PROTOCOL
         * arm (LG-S5, an injective `p_<Name>` token) is what a same-task eu
         * name already goes through (`emit_eu_cname` -> `emit_ct_token`, not
         * the narrower buffered `eu_cname_buf` used only for the ASYNC
         * boundary-crossing name — that whitelist is untouched, so spawning
         * and awaiting a `T ! E` with a sum-typed T still declines exactly as
         * before), and the typedef body's ok field goes through the generic
         * `emit_native_type(ctype_of_type(ok), ...)`, which already spells
         * CT_SUM/CT_PROTOCOL as `velo_cgproto`. No deep copy is needed here
         * either: a SYNC `!` propagation never crosses a task/arena boundary,
         * so DEC-JL-2/3's map-threaded copy (needed only for a spawn/await
         * crossing) is orthogonal to this admission. */
        case CT_SUM:
        case CT_PROTOCOL:
        /* `Array[T] ! E` / `Tensor[T, [dims]] ! E` (the
         * bare-array ok half): a `velo_cgarray *` is ONE POINTER, the same
         * size class as the CT_STRING / CT_STRUCT / CT_LIST_I64 arms above,
         * so it sits inside the by-value union exactly as they do. This arm
         * is the SYNC `!` lowering — an in-task propagation crosses no arena
         * boundary and needs no copy. The CROSSING half is separate and
         * narrower: `eu_cname_buf`'s whitelist admits the ok half for a
         * spawn/await, and `lower_child_future_fulfill` deep-copies it with
         * velo_cgarray_copy. Two questions, two answers — the same split
         * CT_LIST_I64 already documents one arm up. */
        case CT_ARRAY:
        /* `Tuple[...] ! E` (found dogfooding a parse that also
         * has to report how many bytes it consumed): a heterogeneous tuple
         * ok half rides the union BY VALUE, the same "the eu payload can be
         * more than one word" precedent CT_SUM/CT_PROTOCOL (two words) and
         * CT_RANGE-shaped things already set — the "scalar or one pointer"
         * framing above is the COMMON case, not a ceiling. `emit_native_
         * type`'s CT_TUPLE arm already spells the shape's own per-program
         * typedef (`velo_cgtupN_...`) as the `.velo__ok` field, and naming
         * the WHOLE tuple as the eu's own token is `ct_token_buf`'s new
         * CT_TUPLE arm (delegating to `tup_cname_buf`), with `emit_ct_
         * token`'s streamed CT_TUPLE fallback covering a position (a bare
         * sum/protocol) the buffered namer cannot token — same split as the
         * CT_SUM/CT_PROTOCOL arm above. No deep copy is needed HERE either:
         * a SYNC `!` propagation crosses no boundary. The CROSSING half
         * (spawn/await, sync-call-to-async) is separate and narrower:
         * `eu_cname_buf`'s whitelist admits it only when `ct_token_buf`
         * can token every position (so a tuple holding a sum/protocol
         * still declines the CROSSING while lowering fine in-task), and
         * `lower_child_future_fulfill`'s eu-result arm deep-copies it with
         * the tuple's own per-shape `_copy` helper — the SAME helper a
         * bare (non-fallible) tuple result's crossing already calls. */
        case CT_TUPLE:
        /* `T | None ! E` over a by-value payload: the ok member is the
         * payload's `velo_cgopt_*` record, by value like a tuple. */
        case CT_OPTIONAL:
            return CT_ERRUNION;
        default:
            return CT_OTHER;
        }
    }
    case VELO_LT_RANGE:
        return CT_RANGE;
    case VELO_LT_OPTIONAL: {
        /* A by-value scalar payload; every other payload is refused
         * by the checker. A generic `T | None` whose T resolves to an
         * optional or a nullable payload is that payload. */
        const struct velo_lang_type *pt = tsubst_resolve(t->elem);
        if (velo_lang_type_absorbs_none(pt)) {
            return ctype_of_type(pt);
        }
        switch (ctype_of_type(pt)) {
        case CT_INT:
        case CT_FLOAT:
        case CT_BOOL:
        case CT_ENUM:
            return CT_OPTIONAL;
        default:
            return CT_OTHER;
        }
    }
    case VELO_LT_SET: {
        /* A set of an INTEGER-VALUED element (int, bool, enum, char — all
         * stored directly in the int64 slot) reuses the growable velo_list_i64
         * storage as a KEYED body on the shared probe (velo/lang/cgkeyed.h,
         * velo_cgkeyed_int_ops), unique + insertion-ordered,
         * keyed by the int64 slot — which IS value equality for these
         * (an enum its integer value — the ordinal for a plain enum, the
         * assigned value for a @flags / explicit-valued one — a char its code
         * point, a bool 0/1). A
         * Set[str] reuses the same slot storage holding velo_cgstr * pointers,
         * deduplicated by VALUE (velo_cgset_str_*). A set of anything else (a
         * float — ±0/NaN defeat a bit compare; a struct — a raw slot compare is
         * identity, not value) stays boxed. */
        const struct velo_lang_type *e = tsubst_resolve(t->elem);
        if (e == NULL) {
            return CT_OTHER;
        }
        if (e->kind == VELO_LT_INT || e->kind == VELO_LT_BOOL ||
            e->kind == VELO_LT_ENUM || e->kind == VELO_LT_CHAR) {
            return CT_SET_I64;
        }
        if (e->kind == VELO_LT_STRING || type_is_bytes(e)) {
            return CT_SET_STR; /* a bytes element dedups by its bytes exactly
                                  as a str's (design §4.11) */
        }
        /* A set of a struct that has __eq__ AND __hash__ (the checker's set
         * gate) dedups BY VALUE through the struct's generated __hash__/__eq__
         * over the shared keyed probe (velo/lang/cgkeyed.h —
         * hand-written and @derive'd pairs alike). Non-@extern;
         * the UNINSTANTIATED generic decl is excluded, but a generic's
         * per-instantiation CLONE is concrete (its own __eq__), so
         * Set[Box[int]] lowers through the clone. */
        if (e->kind == VELO_LT_STRUCT && e->sdecl != NULL && !e->sdecl->flag &&
            !struct_decl_is_generic(e->sdecl) &&
            method_of(e->sdecl, "__eq__", 6) != NULL &&
            method_of(e->sdecl, "__hash__", 8) != NULL) {
            return CT_SET_STRUCT;
        }
        /* A COMPOSITE element (a tuple of keys) rides the same per-key
         * helper family over its record pointer
         * (docs/composite-keys-design.md). */
        if (keyed_composite_type(e)) {
            return CT_SET_STRUCT;
        }
        return CT_OTHER;
    }
    case VELO_LT_DICT: {
        /* A str-keyed dict is velo_cgdict; every INT-VALUED key kind — int,
         * bool (0/1), enum (its integer value), char (its code point) — rides
         * velo_cgdict_ii, a keyed body on the shared probe whose int64 slot
         * key IS value equality for them (the CT_SET_I64 precedent). The value
         * must be slot-storable (int directly, or a by-pointer native value). A
         * struct key rides CT_DICT_STRUCT below. */
        const struct velo_lang_type *e = tsubst_resolve(t->elem);
        const struct velo_lang_type *k = tsubst_resolve(t->key);
        if (k == NULL || !ct_slot_storable(ctype_of_type(e))) {
            return CT_OTHER;
        }
        if (k->kind == VELO_LT_STRING || type_is_bytes(k)) {
            return CT_DICT_SI; /* a bytes key: velo_cgdict's byte-keyed find
                                  (design §4.11) */
        }
        if (k->kind == VELO_LT_INT || k->kind == VELO_LT_BOOL ||
            k->kind == VELO_LT_ENUM || k->kind == VELO_LT_CHAR) {
            return CT_DICT_II;
        }
        /* A STRUCT key with __eq__ AND __hash__ (the checker's gate) keys BY
         * VALUE through per-struct helpers — same decl conditions as the
         * CT_SET_STRUCT element arm (non-@extern; an uninstantiated generic
         * decl is excluded, a per-instantiation CLONE is concrete). */
        if (k->kind == VELO_LT_STRUCT && k->sdecl != NULL && !k->sdecl->flag &&
            !struct_decl_is_generic(k->sdecl) &&
            method_of(k->sdecl, "__eq__", 6) != NULL &&
            method_of(k->sdecl, "__hash__", 8) != NULL) {
            return CT_DICT_STRUCT;
        }
        if (keyed_composite_type(k)) {
            return CT_DICT_STRUCT; /* a composite key, the set arm's rule */
        }
        return CT_OTHER;
    }
    case VELO_LT_FUNC:
        /* A function value — a lambda or task-as-value — lowered to a
         * POINTER to the per-signature record `velo_cgclosure_<m>`; the
         * recorded type carries the signature (elems / elem) and fn_type_native
         * decides whether it lowers. */
        return CT_FUNC;
    case VELO_LT_ANY:
    case VELO_LT_SUM:
        /* An untyped value, or a sum (`type X = A | B`) — both carried natively
         * only when they hold a struct, as a {tag, obj} tagged pointer
         * (velo_cgproto). A sum is exactly this shape (a variant struct + its
         * tag); native support is narrowly gated (an any/sum param + a
         * struct-pattern match + struct->any coercion), and every other use
         * is DECLINED by its gate, never boxed. The enumerator is named for
         * what it IS: in a checked program an ANY
         * type never survives the recording check (docs/vm-debox-design.md
         * §R9), so this ctype is the sum. */
        return CT_SUM;
    default:
        return CT_OTHER;
    }
}

/* The native C type category of expression node @p n (from its recorded type).
 */
cg_ctype_t
ctype_of(const velo_ast_node_t *n)
{
    /* NULL-safe: an optional child (a `for`'s step, a call's callee) reaches
     * this through several of its ~90 call sites, and an absent one simply has
     * no C type. Guarding here beats guarding at each of them. */
    if (n == NULL) {
        return CT_OTHER;
    }
    /* An EMPTY list/tuple literal is an empty native velo_list_i64 — the
     * element type is irrelevant with no elements — so `len([])` / `for _ in
     * []` don't box. This is node-based (0 items), NOT the type's NULL element:
     * the checker also types a mixed/unjoinable literal (`[1, "hi"]`) as
     * list_of(NULL), and that one MUST still box (its elements aren't
     * slot-compatible), so only a literally-empty literal qualifies. */
    if ((n->kind == VELO_AST_LIST || n->kind == VELO_AST_TUPLE) &&
        n->items.count == 0) {
        return CT_LIST_I64;
    }
    return ctype_of_type(n->rtype);
}

/* Does @p t hold, at any depth of List / Dict / Set / tuple positions, a
 * same-typed tuple that tuple_container_position_ok refuses? */
static bool
holds_refused_uniform_tuple(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_TUPLE:
        if (t->elem != NULL) {
            return !tuple_container_position_ok(t) ||
                   holds_refused_uniform_tuple(t->elem);
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (holds_refused_uniform_tuple(t->elems[i])) {
                return true;
            }
        }
        return false;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_DICT:
        return holds_refused_uniform_tuple(t->elem);
    default:
        return false;
    }
}

/* A MIXED-type tuple holding, at any container depth (`((s, s), 6)`,
 * `(5, [(s, s)])`, `s` a sum), a same-typed tuple that
 * tuple_container_position_ok refuses (its element has no native container
 * shape, e.g. a sum), so the whole tuple has no native ctype. The one reader
 * is the gates' decline wording (native_expr_ok, the LET arm of
 * native_stmt_ok). */
bool
type_is_tuple_holding_uniform_tuple(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || t->kind != VELO_LT_TUPLE || t->elem != NULL ||
        t->elems == NULL) {
        return false;
    }
    return holds_refused_uniform_tuple(t);
}

/**
 * @brief True when @p arg is None-TYPED: the None literal (`str(None)`, every
 * `f"{None}"` hole) or a None-typed call. A None-typed call
 * classifies CT_OTHER (a user task's no-result is CT_VOID), so the recorded
 * type is the one question that covers both.
 *
 * Readers -- the gate and the emitter must agree on this one condition:
 * - codegen_gate.c native_expr_ok's VELO_AST_CALL_BUILTIN_STR arm (admits it);
 * - codegen_expr_builtin.c's VELO_AST_CALL_BUILTIN_STR emitter (its own "None"
 * arm, ahead of the scalar ternary whose else-arm would render it as a bool);
 * - none_call_fills_slot: a None-typed CALL into a
 *   nullable slot runs for its effect and yields the slot's None (its own
 *   readers: lower_native_expr_to and binding_ctype).
 */
bool
expr_is_none_typed(const velo_ast_node_t *arg)
{
    if (arg == NULL) {
        return false;
    }
    if (arg->kind == VELO_AST_NONE) {
        return true;
    }
    const struct velo_lang_type *t =
        arg->rtype != NULL ? tsubst_resolve(arg->rtype) : NULL;
    return t != NULL && t->kind == VELO_LT_NONE;
}

bool
ct_is_scalar(cg_ctype_t t)
{
    return t == CT_INT || t == CT_FLOAT || t == CT_BOOL;
}

/* int or bool: both occupy an int64 slot and a bool is 0/1, so C promotes it to
 * int in the bitwise / shift / integer ops (`&`/`|`/`^`/`~`/`<<`/`//`/`**` …),
 * exactly as the language treats `true`/`false` as 1/0 there. */
bool
ct_is_int_like(cg_ctype_t t)
{
    return t == CT_INT || t == CT_BOOL;
}

/* The two ctypes carried as a {tag, obj} velo_cgproto VALUE rather than a
 * pointer: a sum (CT_SUM) and a protocol. They share one representation, one
 * boundary copy (velo_cgproto_copy) and one None form
 * ({VELO_CGPROTO_NONE_TAG, NULL}), so the places that must treat them alike say
 * so once here instead of spelling the pair out. */
bool
ct_is_cgproto(cg_ctype_t t)
{
    return t == CT_SUM || t == CT_PROTOCOL;
}

/* Can a slot of ctype @p t hold a bare `None`? A cgproto slot (sum/protocol)
 * does via the {VELO_CGPROTO_NONE_TAG, NULL} widening (lower_native_expr_to);
 * a plain STRUCT slot via the ordinary None->NULL cast (lower_slot_store's
 * ct_is_ptr arm); a by-value `T | None` (CT_OPTIONAL) as its absent record,
 * the 0 slot in a container (lower_optional_slot_store). A pointer
 * `T | None` keeps its payload's ctype, so it is asked by TYPE instead
 * (container_elem_takes_none, node_is_nullable). */
bool
ct_slot_takes_none(cg_ctype_t t)
{
    return ct_is_cgproto(t) || t == CT_STRUCT || t == CT_OPTIONAL;
}

/**
 * @brief True when @p rhs is a call to a None-returning task landing in a
 * slot of ctype @p slot that takes None: `c = noop(n)` on
 * a struct local, `xs.append(noop(n))`, `xs[i] = noop(n)`, `m[k] = noop(n)`.
 * Its C spelling is a `void` call, which no slot can take, so it lowers as
 * `(call, <the slot's None>)`. CALLS only: any other None-typed value (a
 * None-typed local) keeps its old path.
 *
 * Readers -- the binding's C type and the value's lowering must agree:
 * - codegen_expr.c lower_native_expr_to (the value: `(call, None)`), which
 *   every typed slot reaches, a container slot through lower_slot_store;
 * - codegen_types_ctype.c binding_ctype's ASSIGN arm (a rebinding `c = noop(n)`
 *   is typed from its TARGET, as `c = None` is; typed from the value it
 *   minted an `int64_t` `c___R___2` the `(call, NULL)` could not fill).
 */
bool
none_call_fills_slot(const velo_ast_node_t *rhs, cg_ctype_t slot)
{
    return rhs != NULL && rhs->kind == VELO_AST_CALL &&
           ct_slot_takes_none(slot) && expr_is_none_typed(rhs);
}

/* The C type name / zero value for a native scalar. */
const char *
ct_cname(cg_ctype_t t)
{
    switch (t) {
    case CT_FLOAT:
        return "double";
    case CT_BOOL:
        return "bool";
    case CT_VOID:
        return "void";
    default:
        return "int64_t";
    }
}

/* The C zero/empty value for a native type, used to initialise a hoisted local
 * before its first assignment. A by-reference kind (struct / list) is a null
 * pointer. */
const char *
ct_zero(cg_ctype_t t)
{
    switch (t) {
    case CT_FLOAT:
        return "0.0";
    case CT_BOOL:
        return "false";
    case CT_STRUCT:
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
    case CT_STRING:
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
    case CT_FILE:
    case CT_SOCKET:
    case CT_CHAN:
    case CT_SHARED:
    case CT_SERVED:
    case CT_ARRAY:
        return "NULL";
    case CT_PROTOCOL:
    case CT_SUM:
        /* The None cgproto, spelled the one way. It was `{0, NULL}`, a SECOND
         * None spelling: harmless while obj is the test, but it made "-1 is the
         * None tag" only half-true — and tag 0 is a real struct, so a
         * zero-value cgproto that ever reached a match arm named the
         * FIRST-declared struct. (The arms now test obj != NULL, so that no
         * longer mismatches; this keeps the two spellings from diverging
         * again.) */
        return "(velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL}";
    case CT_RANGE:
        return "(velo_cgrange){0, 0, 0}"; /* a by-value struct, not a pointer */
    case CT_FUNC:
        /* A POINTER to the per-signature record. */
        return "NULL";
    case CT_ERRUNION:
    case CT_TUPLE:
    case CT_OPTIONAL:
        /* Valid ONLY as a declaration INITIALIZER (`velo_cgeu_X u = {0};`,
         * `velo_cgtup_X t = {0};`) — the per-instantiation type cannot be
         * named from a ctype alone, so a `return` site must wrap it in the
         * compound-literal type itself (the latch guard in
         * emit_native_task_one does). `return {0};` is not C. */
        return "{0}";
    default:
        return "0";
    }
}

/* True for every C type the native backend materialises: the three scalars plus
 * the by-reference (arena-allocated pointer) kinds — a struct and a List[int].
 */
bool
ct_is_native(cg_ctype_t t)
{
    return ct_is_scalar(t) || t == CT_STRUCT || t == CT_LIST_I64 ||
           t == CT_STRING || t == CT_ENUM || t == CT_RANGE || t == CT_SET_I64 ||
           t == CT_SET_STR || t == CT_SET_STRUCT || t == CT_DICT_SI ||
           t == CT_DICT_II || t == CT_DICT_STRUCT || t == CT_PROTOCOL ||
           t == CT_FILE || t == CT_SOCKET || t == CT_CHAN || t == CT_SHARED ||
           t == CT_SERVED || t == CT_FUNC || t == CT_SUM || t == CT_ERRUNION ||
           t == CT_TUPLE || t == CT_ARRAY || t == CT_OPTIONAL;
}

/* True for the by-pointer native types: a container element / dict value of one
 * of these is stored in a 64-bit slot as its pointer, so it is cast (int64_t)
 * on the way in and (T *) on the way out. int/bool/enum store directly.
 *
 * CT_ARRAY is in this set, and it is the ONE entry whose
 * ELEMENTS are not 64-bit slots — which is exactly why it belongs here rather
 * than anywhere else: what the slot contract has to answer for is the
 * `velo_cgarray *` DESCRIPTOR, a single pointer like every sibling, and the
 * storage block hangs off it untouched. The block's own crossing copy is
 * velo_cgarray_copy, reached per element through container_dup_fn's array
 * arms — never through the raw slot dup, which is what a by-reference element
 * always needs (the CT_STRING and cgproto precedents). */
bool
ct_is_ptr(cg_ctype_t t)
{
    /* A handle (ct_is_handle) is a pointer into the minting task's pool,
     * stored in a slot as itself; only an edge whose callee the caller
     * outlives may cross a container of one (cg_container_copy_kind). */
    /* CT_FUNC: a function value is a POINTER to
     * its record (closure.h), so a List / Dict slot holds it as its pointer
     * exactly as a struct's; a CROSSING of a container of one still
     * declines (container_crosses_boundary_ok has no FUNC element arm --
     * the FUNC crossing row is S4). */
    return t == CT_FUNC || ct_is_handle(t) || t == CT_STRUCT ||
           t == CT_LIST_I64 || t == CT_STRING || t == CT_SET_I64 ||
           t == CT_SET_STR || t == CT_SET_STRUCT || t == CT_DICT_SI ||
           t == CT_DICT_II || t == CT_DICT_STRUCT || t == CT_ARRAY;
}

/* Is @p t a HANDLE: a Chan or a shared Dict / Set, one pointer owned by the
 * minting task's channel pool (velo_chan_pool_hold), shared by value and never
 * copied? Read by ct_is_ptr, cg_container_copy_kind's handle arm
 * (container_holds_handles) and tuple_holds_handle, so a container or tuple of
 * either handle kind is admitted, or not, at the same edges; mirrored by
 * ctype_of_type's tuple-position cases (keep them in step). */
bool
ct_is_handle(cg_ctype_t t)
{
    return t == CT_CHAN || t == CT_SHARED || t == CT_SERVED;
}

bool
ct_is_set_body(cg_ctype_t ct)
{
    return ct == CT_SET_I64 || ct == CT_SET_STR || ct == CT_SET_STRUCT;
}

bool
ct_is_dict_body(cg_ctype_t ct)
{
    return ct == CT_DICT_SI || ct == CT_DICT_II || ct == CT_DICT_STRUCT;
}

/* A tuple position a composite key admits: an int-like or str / bytes leaf
 * (never a `str | None`), or a nested composite. */
static bool
keyed_composite_position_ok(const struct velo_lang_type *p)
{
    p = tsubst_resolve(p);
    if (p == NULL) {
        return false;
    }
    switch (p->kind) {
    case VELO_LT_INT:
    case VELO_LT_BOOL:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        return true;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return !p->nullable;
    default:
        return keyed_composite_type(p);
    }
}

/* @ref keyed_composite_type (codegen_types_internal.h). */
bool
keyed_composite_type(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t != NULL && t->kind == VELO_LT_OPTIONAL) {
        /* a by-value `T | None` over an int-like payload (a str one is the
         * NULL str slot, CT_SET_STR / CT_DICT_SI) */
        const struct velo_lang_type *p = tsubst_resolve(t->elem);
        return p != NULL &&
               (p->kind == VELO_LT_INT || p->kind == VELO_LT_BOOL ||
                p->kind == VELO_LT_ENUM || p->kind == VELO_LT_CHAR) &&
               ctype_of_type(t) == CT_OPTIONAL;
    }
    if (t == NULL || t->kind != VELO_LT_TUPLE || t->nullable ||
        t->elems == NULL || t->nelems == 0) {
        return false;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        if (!keyed_composite_position_ok(t->elems[i])) {
            return false;
        }
    }
    cg_ctype_t ct = ctype_of_type(t);
    return ct == CT_TUPLE || ct == CT_LIST_I64;
}

/* @ref ct_set_elem_ok (codegen_types_internal.h). */
bool
ct_set_elem_ok(const velo_ast_node_t *set, cg_ctype_t vct)
{
    switch (ctype_of(set)) {
    case CT_SET_I64:
        return vct == CT_INT || vct == CT_BOOL || vct == CT_ENUM;
    case CT_SET_STR:
        return vct == CT_STRING;
    case CT_SET_STRUCT:
        /* a struct by value, or a composite key at its own ctype (a mixed
         * tuple's record, a uniform tuple's list) */
        return (vct == CT_STRUCT || vct == CT_TUPLE || vct == CT_LIST_I64 ||
                vct == CT_OPTIONAL) &&
               set->rtype != NULL &&
               vct == ctype_of_type(tsubst_resolve(set->rtype->elem));
    default:
        return false;
    }
}

/* Is @p key_ct a valid native KEY-expression ctype for a dict of @p dict_ct?
 * SI takes exactly a str. II takes any INT-VALUED kind — int (a char is
 * CT_INT), bool (0/1), enum (its integer value) — stored and compared as its
 * int64 slot value, which IS value equality for these (the CT_SET_I64
 * precedent). The ONE copy of the decision — asked by the dict-literal,
 * index-read, index-write, dict-comprehension and match-mapping gates. (The
 * `in` gate keys on the dict's VALUE ctype and never re-states this; the
 * checker's assignability keeps a cross-kind key expression out before any
 * gate runs.) */
bool
ct_dict_key_ok(cg_ctype_t dict_ct, cg_ctype_t key_ct)
{
    if (dict_ct == CT_DICT_SI) {
        return key_ct == CT_STRING;
    }
    if (dict_ct == CT_DICT_STRUCT) {
        /* compared BY VALUE via the key struct's __eq__ (the checker already
         * proved the key expr's struct is the dict's key struct), or a
         * composite key's generated rules (a mixed tuple or an optional by
         * value, a uniform tuple as its list). */
        return key_ct == CT_STRUCT || key_ct == CT_TUPLE ||
               key_ct == CT_LIST_I64 || key_ct == CT_OPTIONAL;
    }
    return key_ct == CT_INT || key_ct == CT_BOOL || key_ct == CT_ENUM;
}

/* @ref keyed_key_type (codegen_types_internal.h). */
const struct velo_lang_type *
keyed_key_type(const velo_ast_node_t *c)
{
    const struct velo_lang_type *t =
        c != NULL ? tsubst_resolve(c->rtype) : NULL;
    if (t == NULL) {
        return NULL;
    }
    return tsubst_resolve(t->kind == VELO_LT_DICT ? t->key : t->elem);
}

/* @ref keyed_opt_key_type (codegen_types_internal.h). */
const struct velo_lang_type *
keyed_opt_key_type(const velo_ast_node_t *c)
{
    const struct velo_lang_type *k = keyed_key_type(c);
    return k != NULL && k->kind == VELO_LT_OPTIONAL && keyed_composite_type(k)
               ? k
               : NULL;
}

/* The ctype a keyed-container gate compares KEY / ELEMENT argument @p arg of
 * container @p c by: its own, except a None literal at a key that takes None
 * (`Set[str | None]`, `Dict[str | None, V]`), which is the key's ctype (it
 * lowers to the key's NULL), and any key of a by-value `T | None` key, which
 * is lowered to the key's record (cg_seq_key; the checker proved it is a T,
 * a None or the optional). Read by the set and dict literal gates, the
 * index read and store, `del`, add / remove / discard, dict `pop` and the
 * mapping pattern (`in`, `get` and `setdefault` check no key ctype). */
cg_ctype_t
keyed_arg_ctype(const velo_ast_node_t *c, const velo_ast_node_t *arg)
{
    if (arg != NULL && keyed_opt_key_type(c) != NULL) {
        return CT_OPTIONAL;
    }
    if (arg == NULL || arg->kind != VELO_AST_NONE) {
        return ctype_of(arg);
    }
    const struct velo_lang_type *k = keyed_key_type(c);
    return k != NULL && k->nullable && ctype_of_type(k) == CT_STRING
               ? CT_STRING
               : ctype_of(arg);
}

/* Can a value of this type live in a generic 64-bit list slot / dict value?
 * int, bool and enum store directly; a by-pointer type stores its pointer; a
 * float is bit-reinterpreted into the slot (a double is 64 bits) via
 * velo_cg_f64_to_slot / velo_cg_slot_to_f64 (see emit_slot_store); a tuple,
 * a sum / protocol and a by-value `T | None` ride as cells (ct_slot_cell).
 */
bool
ct_slot_storable(cg_ctype_t t)
{
    /* A heterogeneous TUPLE stores as a pointer to an arena-minted copy
     * (velo_cgtup*_new on store, a deref on read — tuples are immutable, so
     * the shared copy is unobservable); the slot machinery routes it through
     * lower_slot_store / lower_slot_read_open+_close / cg_slot_expr /
     * lower_list_elem_read, the spellings of the slot contract. */
    return t == CT_INT || t == CT_BOOL || t == CT_ENUM || t == CT_FLOAT ||
           t == CT_TUPLE || t == CT_OPTIONAL || t == CT_ERRUNION ||
           ct_is_ptr(t) || ct_is_cgproto(t);
}

/* @ref ct_slot_cell (codegen_types_internal.h) for the full contract. */
bool
ct_slot_cell(cg_ctype_t t)
{
    return t == CT_TUPLE || t == CT_OPTIONAL || t == CT_ERRUNION ||
           ct_is_cgproto(t);
}

/* The STRUCT_DECL a type annotation names, or NULL — from the type the checker
 * recorded on the annotation node (rtype), not a name scan. */
const velo_ast_node_t *
annotation_struct(const cg_t *cg, const velo_ast_node_t *ty)
{
    (void)cg;
    /* The nominal declaration behind a struct OR enum annotation (both keep it
     * in rtype->sdecl); emit_native_type names the C `struct`/`enum` from it. A
     * generic `T` annotation resolves through the active substitution, so a
     * task/param generic over a struct yields the concrete struct's decl. */
    return ty != NULL ? nominal_decl(ty->rtype) : NULL;
}

/* A type annotation's C type, from its recorded resolved type (rtype). */
cg_ctype_t
annotation_ctype(const cg_t *cg, const velo_ast_node_t *ty)
{
    (void)cg;
    return ty != NULL ? ctype_of(ty) : CT_OTHER;
}

/* @ref type_is_bytes (codegen_types_internal.h): whether the recorded type @p t
 * is `bytes` (docs/bytes-design.md §2 — "the one trap and its fence"). A bytes
 * value is CT_STRING over the same `velo_cgstr *` as a str, so every
 * REPRESENTATION site (C type spelling, slot casts, by-reference and
 * immutable-shareable predicates, the errunion ok half, container element
 * storage, the crossing class, concat/eq/cmp/hash/slice helpers) stays keyed
 * on the ctype and never asks this. The sites that are about TEXT semantics —
 * where a bytes and a str DIFFER — ask it, and this is their census; a site
 * that grows a new text-only reading without consulting it fails a parity pin
 * (design §8), not a review:
 *
 * TEXT-semantic readers (each with its own parity pin, tests/lang_cases/
 * codegen.velo `native_bytes_*`):
 *  1. the print render descriptor (rd_intern, codegen_render_desc.c) — a
 * bytes value interns VELO_LT_BYTES, which render.h's walker prints as its
 * repr `b"…"`; the container arms (CT_SET_STR element, CT_DICT_SI
 * key) THREAD the recorded element/key type to it rather than passing NULL,
 *     which is what lets a Set[bytes] / Dict[bytes, V] render its members as
 *     bytes.
 *  2. binding_ctype's string-iterable arm (codegen_types_ctype.c) — `for x in
 * b` binds an INT, a str binds a 1-char str (design §4.7).
 *  3. lower_native_loop_open's string arm (codegen_stmt.c) — the plain
 *     `for` / comprehension element VALUE: velo_cgstr_byte_at vs
 *     velo_cgstr_char.
 *  4. emit_async_loop's indexed bind (codegen_async_loop.c) — the
 *     coop / park-loop element value, the same choice.
 *  5. the lazy generator's step bind (codegen_async_gen.c) — the same choice.
 *  6. the VELO_AST_INDEX emitter's string arm (codegen.c) — `b[i]` is
 *     velo_cgstr_byte (an int 0..255), `s[i]` velo_cgstr_get (design §4.2).
 *  7. the `in` emitter's CT_STRING arm (codegen.c) — `int in b` is
 *     velo_cgstr_has_byte, a bytes/str key velo_cgstr_contains.
 *
 * REPRESENTATION readers (classification, not text — listed so the census is
 * complete):
 *  8. ctype_of_type's SET arm (this file) — Set[bytes] is CT_SET_STR.
 *  9. ctype_of_type's DICT arm (this file) — Dict[bytes, V] is CT_DICT_SI.
 *
 * NOT readers, by design: the literal arm (the emitter's `case
 * VELO_AST_BYTES` and codegen_ctype's literal test) dispatches on the AST
 * node KIND, which already says bytes; the gate (codegen_gate.c) admits
 * every bytes shape by ctype exactly as it admits the str shape, and the
 * emitter arms above are what make that admission sound — gate/emitter
 * agreement by construction, since no gate arm distinguishes the two.
 * Resolves a tsubst var first, so a generic instantiated at `bytes` answers
 * true inside its clone. */
bool
type_is_bytes(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return r != NULL && r->kind == VELO_LT_BYTES;
}

/* @ref tuple_shape_pair_ok (codegen_types_internal.h). */
bool
tuple_shape_pair_ok(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || t->kind != VELO_LT_TUPLE || t->nelems != 2 ||
        t->elems == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < 2; i++) {
        if (!ct_slot_storable(ctype_of_type(tsubst_resolve(t->elems[i])))) {
            return false;
        }
    }
    return true;
}

/* @ref dict_pairs_shape (codegen_types_internal.h). */
cg_dict_pairs_t
dict_pairs_shape(const velo_ast_node_t *xs)
{
    const struct velo_lang_type *lt =
        xs != NULL ? tsubst_resolve(xs->rtype) : NULL;
    if (lt == NULL || lt->kind != VELO_LT_LIST || ctype_of(xs) != CT_LIST_I64) {
        return CG_DICT_PAIRS_NONE;
    }
    const struct velo_lang_type *et = tsubst_resolve(lt->elem);
    if (!tuple_shape_pair_ok(et)) {
        return CG_DICT_PAIRS_NONE;
    }
    cg_ctype_t ect = ctype_of_type(et);
    return ect == CT_LIST_I64 ? CG_DICT_PAIRS_UNIFORM
           : ect == CT_TUPLE  ? CG_DICT_PAIRS_SHAPE
                              : CG_DICT_PAIRS_NONE;
}
