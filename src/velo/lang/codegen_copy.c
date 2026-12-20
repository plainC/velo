/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* THE MINTED COPY GENERATOR: one per-shape deep copy of a
 * container, keyed by the container's TYPE and a MODE, that every copy which
 * no flat runtime dup can make goes through -- `x.deepcopy()` a tuple's
 * container positions and a crossing lambda's captures, and the spawn / await /
 * channel crossings of a bare container -- plus the body of the
 * container-of-struct copy `<pfx><S>__rec` the crossings already named (one
 * loop shape, not two). It is the one copy of the hand-rolled `velo_cgnc_`
 * (tuple positions, captures) and `velo_cgdc_` (`.deepcopy()`) shapes, each
 * with its own "which shapes can I copy" predicate. Design:
 * docs/mutability-design.md
 * ("One copy generator").
 *
 * One helper per C-distinct shape, `velo_cgdc_<token>(arena, src, seen)`:
 * the container's FLAT runtime dup, recorded in the caller's src->copy seen
 * map under the SOURCE pointer, then every slot that is itself by-reference
 * replaced by its own copy through the SAME map -- so an inner object
 * reachable twice copies ONCE and the copy keeps the alias, as the VM's
 * cow_map does. What a slot holds decides how it is copied
 * (cp_slot_t):
 *
 *   - a leaf (int / float / bool / enum, an `@extern` handle): the dup's raw
 *     slot;
 *   - a str of a List: re-minted by the List's own str dup (velo_cglist_
 *     str_dup); of a Set: the set dup re-mints its keys;
 *   - a str VALUE of a Dict (the flat dict dup copies value slots raw): in
 *     DEEP mode the pointer is SHARED -- a str has no mutator and the copy
 *     lives in the arena that holds the original, so no operation can tell a
 *     shared str from a fresh one; in CROSSING mode it is re-minted
 *     (velo_cgstr_dup), since the source arena dies after the crossing;
 *   - a heterogeneous all-leaf tuple: SHARED in DEEP mode (immutable, same
 *     arena); otherwise -- a CROSSING, or a tuple holding a container -- the
 *     slot is re-minted (`___I___new`) from the shape's
 * `___I___copy___I___rec`, same map, so a container inside a tuple keeps its
 * aliases (cp_tuple_copies);
 *   - a container this generator mints: its own velo_cgdc_ helper, same map;
 *   - a container OF STRUCTS (List / Set / Dict of a boundary-copyable,
 *     non-generic struct): that shape's `<pfx><S>__rec`, same map -- the
 *     struct's map-threaded __rec worker per element;
 *   - a tuple holding such a struct (cp_tuple_struct), a sum / protocol or a
 *     function value: as any tuple slot, its `___I___copy___I___rec` copying
 * the position on the same map (the shape reaching a struct makes it a graph
 * node);
 *   - a GENERIC struct: its instantiation's own `__rec`, same map (one
 *     instantiation, no `<pfx><S>__rec` to name; the shape reaching it makes
 *     it a graph node);
 *   - a sum / protocol: its cell re-minted around velo_cgproto_copy__rec, a
 *     function value: velo_cgclosure_copy_<m>___I___rec, an Array:
 *     velo_cgarray_copy__rec -- each on the same map.
 *
 * A struct FIELD whose type is a minted shape (cg_copy_minted_field_ok: one
 * reaching a struct only through an inner container of structs, admitted on
 * the struct admission's own cycle-guard stack) copies through the CROSSING
 * helper too, on the struct worker's own map
 * (emit_native_struct_copy_fields). A tuple FIELD (cg_copy_tuple_field_ok)
 * copies through the shape's `___I___copy___I___rec` on that same map.
 *
 * The MODE is the copy's destination: DEEP (`.deepcopy()`: the task's own
 * arena, immutable slots may stay shared) or CROSSING (a spawn / await /
 * channel region or a capture copy: every by-reference slot re-minted). A
 * shape whose two modes have one C body has one name (the token names the
 * BODY, cp_token), so a program using a shape both ways emits it once. The
 * SHALLOW copy (`.copy()`) is the flat runtime dup itself (container_dup_fn)
 * and needs no minted helper.
 *
 * ADMISSION is cg_copy_minted_ok; the crossing table reads it after the flat
 * mechanism (container_crosses_boundary_ok + byref_copy_kind) declined, so a
 * shape a flat dup copies keeps that dup (codegen_cross.c,
 * cg_container_copy_kind). A capture reads the same flat-then-minted order
 * (capture_type_crosses_boundary_ok, cg_copy_value_push). A tuple position
 * keeps its own narrower, leaf-only admission (tup_pos_copies) and asks this
 * generator only for the helper's name and definition. */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/type.h"

/* How a container's SLOT is copied after the flat dup. */
typedef enum {
    CP_SLOT_RAW,     /* a leaf, an `@extern` handle, or (DEEP) an immutable str
                        Dict value / leaf tuple: the dup's slot as is */
    CP_SLOT_STR,     /* a str of a List: the List's str dup re-mints it */
    CP_SLOT_STRDUP,  /* (CROSSING) a str VALUE of a Dict: velo_cgstr_dup */
    CP_SLOT_TUP,     /* a tuple (by pointer): re-minted through its shape's
                        `___I___copy___I___rec` + `___I___new`, same map */
    CP_SLOT_NEST,    /* a container this generator mints: velo_cgdc_<inner> */
    CP_SLOT_SREC,    /* a container of structs: <pfx><S>__rec */
    CP_SLOT_GSTRUCT, /* a generic struct: its instantiation's `__rec` */
    CP_SLOT_PROTO,   /* a sum / protocol cell: velo_cgproto_copy__rec */
    CP_SLOT_FN,      /* a function value: velo_cgclosure_copy_<m>___I___rec */
    CP_SLOT_ARR,     /* an Array: velo_cgarray_copy__rec */
    CP_SLOT_CHAN,    /* (CROSSING) a Chan: shared, velo_chan_copy_share */
    CP_SLOT_OPT      /* (CROSSING) a by-value `T | None` record: re-minted
                        through its family's `___I___cell` */
} cp_slot_t;

static bool cp_container_ok(const cg_t *cg, const struct velo_lang_type *t,
                            cg_copy_mode_t mode, bool admit);
static bool cp_shape_reaches_struct(const cg_t *cg,
                                    const struct velo_lang_type *t,
                                    cg_copy_mode_t mode,
                                    const velo_ast_node_t *es, cg_ctype_t ft);
static bool cp_tuple_reaches_struct(const struct velo_lang_type *e,
                                    const velo_ast_node_t *es);

/* @ref cg_tuple_positions_agree (codegen_copy_internal.h). */
bool
cg_tuple_positions_agree(const struct velo_lang_type *t)
{
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (!velo_lang_type_eq(tsubst_deep(t->elems[i]),
                               tsubst_deep(t->elem))) {
            return false;
        }
    }
    return true;
}

/* Is @p t a container whose flat dup this generator wraps (a List, a Set of
 * ints / strs, a Dict with a str / int-kind key, a Set / Dict over a
 * composite key, or a UNIFORM tuple, which shares the List lowering)? */
static bool
cp_is_container(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_DICT:
        break;
    case VELO_LT_TUPLE:
        if (t->elem == NULL) {
            return false; /* a heterogeneous tuple is a by-value shape */
        }
        if (!cg_tuple_positions_agree(t)) {
            return false;
        }
        break;
    default:
        return false;
    }
    switch (ctype_of_type(t)) {
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_DICT_SI:
    case CT_DICT_II:
        return true;
    case CT_SET_STRUCT:
        /* a composite-keyed Set (a struct-keyed one copies through its
         * struct's own `__rec`) */
        return keyed_composite_type(t->elem);
    case CT_DICT_STRUCT:
        return keyed_composite_type(t->key);
    default:
        return false;
    }
}

/* The key of a composite-keyed Dict @p t (cp_is_container holds), whose
 * slots the copy re-mints after the flat dup; NULL for any other container (a
 * composite-keyed Set's elements are its ordinary slots). */
static const struct velo_lang_type *
cp_composite_key(const struct velo_lang_type *t)
{
    return ctype_of_type(t) == CT_DICT_STRUCT ? tsubst_resolve(t->key) : NULL;
}

/* Is @p e a heterogeneous tuple every position of which is a leaf value (a
 * number, a bool, an enum, a str)? */
static bool
cp_flat_tuple(const struct velo_lang_type *e)
{
    if (e == NULL || e->kind != VELO_LT_TUPLE || e->elem != NULL ||
        e->elems == NULL || ctype_of_type(e) != CT_TUPLE) {
        return false;
    }
    for (uint32_t i = 0; i < e->nelems; i++) {
        switch (ctype_of_type(tsubst_resolve(e->elems[i]))) {
        case CT_INT:
        case CT_FLOAT:
        case CT_BOOL:
        case CT_ENUM:
        case CT_STRING:
        case CT_OPTIONAL: /* a by-value `T | None` record */
            break;
        default:
            return false;
        }
    }
    return true;
}

/* How much of a tuple walk (cp_tuple_copies) is asked: @p path NULL and
 * @p admit true takes each by-reference position's own public admission;
 * @p path set asks a struct and a sum on that cycle-guard stack; @p admit
 * false takes them by SHAPE alone, for a caller asking on its own stack. */
typedef struct {
    bool admit;
    const velo_ast_node_t **path;
    int depth;
} cp_ask_t;

/* The generic struct of slot / position @p pos, NULL for anything else (a
 * non-generic struct, an `@extern` handle). */
static const velo_ast_node_t *
cp_generic_struct(const struct velo_lang_type *pos)
{
    const velo_ast_node_t *sd = nominal_decl(tsubst_resolve(pos));
    return sd != NULL && sd->kind == VELO_AST_STRUCT_DECL && !sd->flag &&
                   struct_decl_is_generic(sd)
               ? sd
               : NULL;
}

/* Is struct position @p pos one the shape's `___I___copy___I___rec` copies
 * through the struct's map-threaded `__rec`: a struct, under its instantiation,
 * whose copy is emitted? Graph-ness is not asked here (that would recurse
 * through program_copy_minted_reaches_struct): a shape reaching the struct
 * through a tuple slot is what MAKES it a graph node (cp_shape_reaches_struct).
 */
static bool
cp_tuple_struct(const cg_t *cg, const struct velo_lang_type *pos,
                const cp_ask_t *ask)
{
    const velo_ast_node_t *sd = nominal_decl(tsubst_resolve(pos));
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
        struct_is_extern_handle(sd)) {
        return false;
    }
    if (ask->path != NULL) {
        return struct_type_copyable_path_ok(cg, pos, ask->path, ask->depth);
    }
    return !ask->admit || struct_type_boundary_copyable(cg, pos);
}

/* Is tuple @p e one whose shape's `___I___copy___I___rec` deep-copies every
 * position (a leaf, a str, a container position the shape's copy re-mints --
 * tup_pos_copies --, a struct through its `__rec` -- cp_tuple_struct --, a sum
 * / protocol, a function value, or a nested tuple of the same), so a container
 * slot can hold its copy re-minted by `___I___new`? */
static bool
cp_tuple_copies(const cg_t *cg, const struct velo_lang_type *e,
                const cp_ask_t *ask)
{
    char tn[CG_CNAME_BUF_MAX];
    if (e == NULL || e->kind != VELO_LT_TUPLE || e->elem != NULL ||
        e->elems == NULL || !tup_shape_cname_buf(cg, e, tn, sizeof tn)) {
        return false;
    }
    for (uint32_t i = 0; i < e->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(e->elems[i]);
        switch (ctype_of_type(pos)) {
        case CT_INT:
        case CT_FLOAT:
        case CT_BOOL:
        case CT_ENUM:
        case CT_STRING:
        case CT_OPTIONAL: /* copied by value with the record */
            break;
        case CT_CHAN:
            /* shared, as a struct's Chan field is (velo_chan_copy_share) */
            if (!cg_chan_field_shared()) {
                return false;
            }
            break;
        case CT_TUPLE:
            if (!cp_tuple_copies(cg, pos, ask)) {
                return false;
            }
            break;
        case CT_STRUCT:
            if (!cp_tuple_struct(cg, pos, ask)) {
                return false;
            }
            break;
        case CT_SUM:
        case CT_PROTOCOL:
            if (ask->path != NULL
                    ? !cgproto_type_copyable_path_ok(cg, pos, ask->path,
                                                     ask->depth)
                    : ask->admit &&
                          !cgproto_elem_type_crosses_boundary_ok(cg, pos)) {
                return false;
            }
            break;
        case CT_FUNC:
            if (fn_sig_index(cg, pos) < 0 ||
                ((ask->path != NULL || ask->admit) &&
                 !fn_sig_crosses_boundary_ok(cg, pos))) {
                return false;
            }
            break;
        default:
            if (!tup_pos_copies(cg, pos)) {
                return false;
            }
            break;
        }
    }
    return true;
}

/* @ref cg_copy_tuple_field_ok (codegen_copy_internal.h). */
bool
cg_copy_tuple_field_ok(const cg_t *cg, const struct velo_lang_type *t,
                       const velo_ast_node_t **path, int depth)
{
    const cp_ask_t ask = {true, path, depth};
    return cp_tuple_copies(cg, tsubst_resolve(t), &ask);
}

/* The element struct of slot @p e when it is a container of structs the
 * generator copies through `<pfx><S>__rec` -- cp_struct_container's shape
 * test without its admission, so a caller can ask the admission on its own
 * cycle-guard path. */
static const velo_ast_node_t *
cp_struct_container_shape(const struct velo_lang_type *e)
{
    e = tsubst_resolve(e);
    if (e == NULL || container_copy_pfx(ctype_of_type(e)) == NULL) {
        return NULL;
    }
    const velo_ast_node_t *es = container_elem_struct_of(e);
    return es != NULL && !struct_decl_is_generic(es) ? es : NULL;
}

/* The element struct of container @p e when @p e is a container OF STRUCTS
 * whose `<pfx><S>__rec` copy exists for it: a List / struct Set / str- or
 * int-keyed Dict of a NON-GENERIC struct the boundary copy admits
 * (container_crosses_boundary_ok, the same test the flat crossing makes) --
 * NULL otherwise. */
static const velo_ast_node_t *
cp_struct_container(const cg_t *cg, const struct velo_lang_type *e)
{
    const velo_ast_node_t *es = cp_struct_container_shape(e);
    return es != NULL && container_crosses_boundary_ok(cg, tsubst_resolve(e))
               ? es
               : NULL;
}

/* How slot type @p e of a container of ctype @p outer is copied in @p mode;
 * false when this generator has no copy for it (a struct element, a sum /
 * function the crossing admission refuses, a tuple with a function / sum
 * position, a container that itself does not qualify). @p admit false takes a
 * container of structs, a sum and a function value by SHAPE alone, for a
 * caller already asking their copyability on its own cycle-guard stack. */
static bool
cp_slot_of_ex(const cg_t *cg, cg_ctype_t outer, const struct velo_lang_type *e,
              cg_copy_mode_t mode, bool admit, cp_slot_t *how)
{
    e = tsubst_resolve(e);
    if (e == NULL) {
        return false;
    }
    switch (ctype_of_type(e)) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_ENUM:
        *how = CP_SLOT_RAW;
        return true;
    case CT_STRING:
        if (outer == CT_LIST_I64) {
            *how = CP_SLOT_STR;
        } else if (outer == CT_DICT_SI || outer == CT_DICT_II ||
                   outer == CT_DICT_STRUCT) {
            *how = mode == CG_COPY_CROSSING ? CP_SLOT_STRDUP : CP_SLOT_RAW;
        } else {
            *how = CP_SLOT_RAW; /* a Set[str]: its dup re-mints the keys */
        }
        return true;
    case CT_TUPLE:
        if (mode == CG_COPY_DEEP && cp_flat_tuple(e)) {
            *how = CP_SLOT_RAW; /* immutable, same arena: shared */
            return true;
        }
        *how = CP_SLOT_TUP;
        return cp_tuple_copies(cg, e, &(const cp_ask_t){admit, NULL, 0});
    case CT_STRUCT: {
        const velo_ast_node_t *sd = nominal_decl(e);
        if (cp_generic_struct(e) != NULL) {
            *how = CP_SLOT_GSTRUCT;
            return !admit || struct_type_boundary_copyable(cg, e);
        }
        *how = CP_SLOT_RAW;
        return sd != NULL && struct_is_extern_handle(sd);
    }
    case CT_SUM:
    case CT_PROTOCOL:
        /* the cell re-minted around the variant's own copy, on the map */
        *how = CP_SLOT_PROTO;
        return outer != CT_SET_I64 && outer != CT_SET_STR &&
               (!admit || cgproto_elem_type_crosses_boundary_ok(cg, e));
    case CT_FUNC:
        /* the record re-minted through the signature's dispatcher */
        *how = CP_SLOT_FN;
        return fn_sig_index(cg, e) >= 0 &&
               (!admit || fn_sig_crosses_boundary_ok(cg, e));
    case CT_ARRAY:
        *how = CP_SLOT_ARR;
        return type_crosses_by_aligned_copy(e) &&
               cg_array_dtype_name(e) != NULL;
    case CT_CHAN:
        /* A List / Dict value holds the channel by pointer: the copy shares
         * it, counted inside a channel envelope. A non-sharing edge (a
         * result) takes none; a DEEP copy of a channel is not this walk's. */
        *how = CP_SLOT_CHAN;
        return mode == CG_COPY_CROSSING &&
               (outer == CT_LIST_I64 || outer == CT_DICT_SI ||
                outer == CT_DICT_II || outer == CT_DICT_STRUCT) &&
               (!admit || cg_chan_field_shared());
    case CT_OPTIONAL:
        /* an immutable record: shared in DEEP mode (same arena) */
        *how = mode == CG_COPY_CROSSING ? CP_SLOT_OPT : CP_SLOT_RAW;
        return true;
    default:
        break;
    }
    if (cp_is_container(e) && cp_container_ok(cg, e, mode, admit)) {
        *how = CP_SLOT_NEST;
        return true;
    }
    if ((admit ? cp_struct_container(cg, e) : cp_struct_container_shape(e)) !=
        NULL) {
        *how = CP_SLOT_SREC;
        return true;
    }
    return false;
}

static bool
cp_slot_of(const cg_t *cg, cg_ctype_t outer, const struct velo_lang_type *e,
           cg_copy_mode_t mode, cp_slot_t *how)
{
    return cp_slot_of_ex(cg, outer, e, mode, true, how);
}

static bool
cp_container_ok(const cg_t *cg, const struct velo_lang_type *t,
                cg_copy_mode_t mode, bool admit)
{
    t = tsubst_resolve(t);
    cp_slot_t how;
    if (!cp_is_container(t) ||
        !cp_slot_of_ex(cg, ctype_of_type(t), t->elem, mode, admit, &how)) {
        return false;
    }
    /* a composite-keyed Dict's keys are slots of their own */
    return ctype_of_type(t) != CT_DICT_STRUCT ||
           cp_slot_of_ex(cg, CT_SET_STRUCT, t->key, mode, admit, &how);
}

/* The kind letter(s) of a container ctype inside a token. */
static const char *
cp_kind_token(cg_ctype_t ct)
{
    switch (ct) {
    case CT_LIST_I64:
        return "L";
    case CT_SET_I64:
        return "Si";
    case CT_SET_STR:
        return "Ss";
    case CT_SET_STRUCT:
        return "SS";
    case CT_DICT_SI:
        return "Ds";
    case CT_DICT_STRUCT:
        return "Dk";
    default: /* CT_DICT_II: the only other kind a caller passes */
        return "Di";
    }
}

static bool cp_token_ex(const cg_t *cg, const struct velo_lang_type *t,
                        cg_copy_mode_t mode, bool admit, char *buf, size_t cap);

/* The token part of a slot of type @p e copied as @p how, behind container
 * kind @p kind: a nested slot carries the inner token length-prefixed so two
 * tokens can never run together; a container-of-structs slot carries its own
 * kind and the struct's token. */
static bool
cp_slot_token(const cg_t *cg, const char *kind, const struct velo_lang_type *e,
              cp_slot_t how, cg_copy_mode_t mode, bool admit, char *buf,
              size_t cap)
{
    e = tsubst_resolve(e);
    char inner[CG_CNAME_BUF_MAX];
    int n = -1;
    switch (how) {
    case CP_SLOT_NEST:
        if (!cp_token_ex(cg, e, mode, admit, inner, sizeof inner)) {
            return false;
        }
        n = snprintf(buf, cap, "%s_n%zu_%s", kind, strlen(inner), inner);
        break;
    case CP_SLOT_SREC: {
        char stok[CG_CNAME_BUF_MAX];
        if (!struct_token_buf(cg, cp_struct_container_shape(e), stok,
                              sizeof stok)) {
            return false;
        }
        int m = snprintf(inner, sizeof inner, "%s_%s",
                         cp_kind_token(ctype_of_type(e)), stok);
        if (m <= 0 || (size_t)m >= sizeof inner) {
            return false;
        }
        n = snprintf(buf, cap, "%s_c%zu_%s", kind, strlen(inner), inner);
        break;
    }
    case CP_SLOT_TUP:
        if (!tup_shape_cname_buf(cg, e, inner, sizeof inner)) {
            return false;
        }
        n = snprintf(buf, cap, "%s_t%zu_%s", kind, strlen(inner), inner);
        break;
    case CP_SLOT_GSTRUCT:
        if (!struct_inst_token_buf(cg, e, inner, sizeof inner)) {
            return false;
        }
        n = snprintf(buf, cap, "%s_g%zu_%s", kind, strlen(inner), inner);
        break;
    case CP_SLOT_STR:
        n = snprintf(buf, cap, "%s_s", kind);
        break;
    case CP_SLOT_PROTO:
        n = snprintf(buf, cap, "%s_p", kind);
        break;
    case CP_SLOT_FN: {
        const char *m = cg->fnsigs[fn_sig_index(cg, e)].mangle;
        n = snprintf(buf, cap, "%s_f%zu_%s", kind, strlen(m), m);
        break;
    }
    case CP_SLOT_ARR:
        n = snprintf(buf, cap, "%s_a%s", kind, cg_array_dtype_name(e));
        break;
    case CP_SLOT_STRDUP:
        n = snprintf(buf, cap, "%s_x", kind);
        break;
    case CP_SLOT_OPT:
        if (!opt_cname_buf(cg, e, inner, sizeof inner)) {
            return false;
        }
        n = snprintf(buf, cap, "%s_o%zu_%s", kind, strlen(inner), inner);
        break;
    case CP_SLOT_CHAN:
        n = snprintf(buf, cap, "%s_h", kind);
        break;
    case CP_SLOT_RAW:
        n = snprintf(buf, cap, "%s_r", kind);
        break;
    }
    return n > 0 && (size_t)n < cap;
}

/* The name token of minted shape @p t in @p mode (cp_container_ok holds):
 * the runtime container kind, then how its slots are copied -- NOT the
 * element type itself, since the helper's C is a function of those two alone
 * (a List[int] and a List[float] inside a List share one; Dict[str, List[int]]
 * is one body in both modes, Dict[str, str] two). A composite-keyed Dict
 * adds how its keys are copied, length-prefixed. */
static bool
cp_token_ex(const cg_t *cg, const struct velo_lang_type *t, cg_copy_mode_t mode,
            bool admit, char *buf, size_t cap)
{
    t = tsubst_resolve(t);
    cp_slot_t how;
    if (!cp_is_container(t) ||
        !cp_slot_of_ex(cg, ctype_of_type(t), t->elem, mode, admit, &how)) {
        return false;
    }
    const char *kind = cp_kind_token(ctype_of_type(t));
    if (ctype_of_type(t) != CT_DICT_STRUCT) {
        return cp_slot_token(cg, kind, t->elem, how, mode, admit, buf, cap);
    }
    cp_slot_t khow;
    char ktok[CG_CNAME_BUF_MAX];
    char vtok[CG_CNAME_BUF_MAX];
    if (!cp_slot_of_ex(cg, CT_SET_STRUCT, t->key, mode, admit, &khow) ||
        !cp_slot_token(cg, "K", t->key, khow, mode, admit, ktok, sizeof ktok) ||
        !cp_slot_token(cg, kind, t->elem, how, mode, admit, vtok,
                       sizeof vtok)) {
        return false;
    }
    int n = snprintf(buf, cap, "%s_k%zu_%s", vtok, strlen(ktok), ktok);
    return n > 0 && (size_t)n < cap;
}

static bool
cp_token(const cg_t *cg, const struct velo_lang_type *t, cg_copy_mode_t mode,
         char *buf, size_t cap)
{
    return cp_token_ex(cg, t, mode, true, buf, cap);
}

/* @ref cg_copy_minted_name (codegen_copy_internal.h). */
bool
cg_copy_minted_name(const cg_t *cg, const struct velo_lang_type *t,
                    cg_copy_mode_t mode, char *buf, size_t cap)
{
    char tok[CG_CNAME_BUF_MAX];
    if (!cp_token(cg, t, mode, tok, sizeof tok)) {
        return false;
    }
    int n = snprintf(buf, cap, "velo_cgdc_%s", tok);
    return n > 0 && (size_t)n < cap;
}

/* @ref cg_copy_minted_ok (codegen_copy_internal.h). */
bool
cg_copy_minted_ok(const cg_t *cg, const struct velo_lang_type *t,
                  cg_copy_mode_t mode)
{
    char name[CG_CNAME_BUF_MAX];
    /* nameable: the call site needs the WHOLE `velo_cgdc_<token>` to fit */
    return cg_copy_minted_name(cg, t, mode, name, sizeof name);
}

/* Do the slots of @p t, at any depth, hold only leaves (a number, a bool, an
 * enum, a str) through containers and tuples -- no struct, sum, function or
 * Array? A pure type walk: it asks nothing about struct copyability. */
static bool
cp_type_struct_free(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    switch (ctype_of_type(t)) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_ENUM:
    case CT_STRING:
    case CT_OPTIONAL: /* a by-value `T | None` record */
        return true;
    case CT_TUPLE:
        if (t->elem != NULL) {
            return cp_type_struct_free(t->elem);
        }
        for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
            if (!cp_type_struct_free(t->elems[i])) {
                return false;
            }
        }
        return t->elems != NULL;
    default:
        break;
    }
    return cp_is_container(t) && cp_type_struct_free(t->elem);
}

/* Is @p e a container (cp_is_container) of sums / protocols, function values
 * or Arrays -- one the flat mechanism copies per element, whose copyability
 * the field walk asks on the struct admission's own stack? */
static bool
cp_byref_leaf_container(const struct velo_lang_type *e)
{
    if (!cp_is_container(e)) {
        return false;
    }
    switch (ctype_of_type(tsubst_resolve(e->elem))) {
    case CT_SUM:
    case CT_PROTOCOL:
    case CT_FUNC:
    case CT_ARRAY:
        return true;
    default:
        return false;
    }
}

/* cg_copy_minted_field_ok's slot walk, without the name budget. A tuple or a
 * generic struct slot asks on the admission's own stack. */
static bool
cp_field_ok_rec(const cg_t *cg, const struct velo_lang_type *t,
                const velo_ast_node_t **path, int depth)
{
    t = tsubst_resolve(t);
    if (!cp_is_container(t)) {
        return false;
    }
    if (cp_type_struct_free(t)) {
        return cg_copy_minted_ok(cg, t, CG_COPY_CROSSING);
    }
    const struct velo_lang_type *e = tsubst_resolve(t->elem);
    if (ctype_of_type(e) == CT_CHAN) {
        return cg_copy_minted_ok(cg, t, CG_COPY_CROSSING);
    }
    if (cp_struct_container_shape(e) != NULL || cp_byref_leaf_container(e)) {
        return container_crosses_boundary_path_ok(cg, e, path, depth);
    }
    if (ctype_of_type(e) == CT_TUPLE) {
        return cg_copy_tuple_field_ok(cg, e, path, depth);
    }
    if (cp_generic_struct(e) != NULL) {
        return struct_type_copyable_path_ok(cg, e, path, depth);
    }
    return cp_is_container(e) && cp_field_ok_rec(cg, e, path, depth);
}

/* @ref cg_copy_minted_field_ok (codegen_copy_internal.h). */
bool
cg_copy_minted_field_ok(const cg_t *cg, const struct velo_lang_type *t,
                        const velo_ast_node_t **path, int depth)
{
    if (!cp_field_ok_rec(cg, t, path, depth)) {
        return false;
    }
    /* The helper must be nameable as the emitter names it; the token is
     * taken by SHAPE so it asks no struct copyability off the guard stack. */
    char tok[CG_CNAME_BUF_MAX];
    char name[CG_CNAME_BUF_MAX];
    if (!cp_token_ex(cg, t, CG_COPY_CROSSING, false, tok, sizeof tok)) {
        return false;
    }
    int n = snprintf(name, sizeof name, "velo_cgdc_%s", tok);
    return n > 0 && (size_t)n < sizeof name;
}

/* @ref cg_copy_minted_field_reaches_struct (codegen_copy_internal.h). */
bool
cg_copy_minted_field_reaches_struct(const cg_t *cg,
                                    const struct velo_lang_type *t,
                                    const velo_ast_node_t *es, cg_ctype_t ft)
{
    t = tsubst_resolve(t);
    if (t != NULL && ctype_of_type(t) == CT_TUPLE) {
        return ft == CT_OTHER && t->elems != NULL &&
               cp_tuple_reaches_struct(t, es);
    }
    return t != NULL && cp_is_container(t) && !cp_type_struct_free(t) &&
           !container_crosses_boundary_ok(cg, t) &&
           cp_shape_reaches_struct(cg, t, CG_COPY_CROSSING, es, ft);
}

/* Write the slot-replacement loop over column @p slots of `velo__r`
 * (already the recorded flat dup) for by-reference slot kind
 * @p how: a Dict's str value re-minted, a tuple (shape @p etok) re-minted
 * from its `___I___copy___I___rec`, an inner minted container through
 * velo_cgdc_<etok>, an inner container of struct @p es (of ctype @p ect)
 * through its
 * `<pfx><S>__rec`, a generic struct of instance type @p e through its `__rec`,
 * a sum / protocol cell, a function value or an Array through its `__rec`
 * copy -- all but the str threading the shared map. */
static void
cp_emit_slot_loop(cg_t *cg, const char *slots, cp_slot_t how, const char *etok,
                  const velo_ast_node_t *es, const struct velo_lang_type *e)
{
    cg_ctype_t ect = ctype_of_type(e);
    fprintf(cg->out,
            "    for (int64_t velo__i = 0; velo__i < velo__r->velo__len; "
            "velo__i++) {\n"
            "        velo__r->%s[velo__i] = (int64_t)(uintptr_t)",
            slots);
    switch (how) {
    case CP_SLOT_STRDUP:
        fprintf(cg->out,
                "velo_cgstr_dup(velo__a, (const velo_cgstr *)(uintptr_t)"
                "velo__r->%s[velo__i]);\n",
                slots);
        break;
    case CP_SLOT_NEST:
        fprintf(cg->out,
                "velo_cgdc_%s(velo__a, (%s *)(uintptr_t)velo__r->%s[velo__i], "
                "velo__seen);\n",
                etok, container_c_type(ect), slots);
        break;
    case CP_SLOT_TUP:
        /* etok is the tuple shape's C name here */
        fprintf(cg->out,
                "%s" VELO_MANGLE_JOINT_INTERNAL
                "new(velo__a, %s" VELO_MANGLE_JOINT_INTERNAL
                "copy" VELO_MANGLE_JOINT_INTERNAL
                "rec(velo__a, *(%s *)(uintptr_t)"
                "velo__r->%s[velo__i], velo__seen));\n",
                etok, etok, etok, slots);
        break;
    case CP_SLOT_SREC:
        emit_user_name(cg, container_copy_pfx(ect), es);
        fprintf(cg->out,
                VELO_MANGLE_JOINT_INTERNAL
                "rec(velo__a, (const %s *)(uintptr_t)velo__r->%s[velo__i], "
                "velo__seen);\n",
                container_c_type(ect), slots);
        break;
    case CP_SLOT_GSTRUCT:
        emit_copy_cname(cg, es, e);
        fputs(VELO_MANGLE_JOINT_INTERNAL "rec(velo__a, (const struct ",
              cg->out);
        emit_struct_cname(cg, es, e);
        fprintf(cg->out, " *)(uintptr_t)velo__r->%s[velo__i], velo__seen);\n",
                slots);
        break;
    case CP_SLOT_PROTO:
        fprintf(cg->out,
                "velo_cgproto_cell(velo__a, velo_cgproto_copy__rec(velo__a, "
                "velo_cgproto_slot_get(velo__r->%s[velo__i]), velo__seen));\n",
                slots);
        break;
    case CP_SLOT_FN:
        /* etok is the signature's mangle here */
        fprintf(cg->out,
                "velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL
                "rec(velo__a, (velo_cgclosure_%s *)"
                "(uintptr_t)velo__r->%s[velo__i], velo__seen);\n",
                etok, etok, slots);
        break;
    case CP_SLOT_ARR:
        /* etok is the dtype's name here */
        fprintf(cg->out,
                "velo_cgarray_copy__rec(velo__a, VELO_DTYPE_%s, (const "
                "velo_cgarray *)(uintptr_t)velo__r->%s[velo__i], "
                "velo__seen);\n",
                etok, slots);
        break;
    case CP_SLOT_OPT:
        /* etok is the optional family's C name here */
        fprintf(cg->out,
                "%s" VELO_MANGLE_JOINT_INTERNAL
                "cell(velo__a, %s" VELO_MANGLE_JOINT_INTERNAL
                "slot_get(velo__r->%s[velo__i]));\n",
                etok, etok, slots);
        break;
    case CP_SLOT_CHAN:
        fprintf(cg->out,
                "velo_chan_copy_share((struct velo_chan *)(uintptr_t)"
                "velo__r->%s[velo__i]);\n",
                slots);
        break;
    case CP_SLOT_RAW:
    case CP_SLOT_STR:
        break; /* no loop: the caller never asks */
    }
    fputs("    }\n", cg->out);
}

/* Make slot kind @p how of slot type @p e ready to copy in @p mode: an
 * inner minted container's helper emitted first, and @p etok (@p cap bytes)
 * the name the slot loop calls (an inner token, a tuple shape, an optional
 * family, a signature's mangle, a dtype). False when it has none, after
 * cg_fail. */
static bool
cp_slot_prepare(cg_t *cg, const struct velo_lang_type *e, cp_slot_t how,
                cg_copy_mode_t mode, char *etok, size_t cap)
{
    etok[0] = '\0';
    if (how == CP_SLOT_NEST) {
        emit_copy_minted(cg, e, mode);
        if (cg->failed) {
            return false;
        }
        if (!cp_token(cg, e, mode, etok, cap)) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a minted copy's nested slot could not be named");
            return false;
        }
        return true;
    }
    if (how == CP_SLOT_TUP && !tup_shape_cname_buf(cg, e, etok, cap)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a minted copy's tuple slot could not be named");
        return false;
    }
    if (how == CP_SLOT_GSTRUCT &&
        !struct_is_graph_node_inst(cg, nominal_decl(e), e)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a minted copy's generic struct slot has no __rec worker");
        return false;
    }
    if (how == CP_SLOT_OPT && !opt_cname_buf(cg, e, etok, cap)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a minted copy's optional slot could not be named");
        return false;
    }
    if (how == CP_SLOT_FN || how == CP_SLOT_ARR) {
        const char *nm =
            how == CP_SLOT_FN ? fn_mangle_of(cg, e) : cg_array_dtype_name(e);
        (void)snprintf(etok, cap, "%s", nm);
    }
    return true;
}

/* The flat dup a minted copy of container ctype @p ct (slots copied as
 * @p how) starts from: a List of str dups its strings itself; a
 * composite-keyed Set / Dict carries the source's CACHED hashes (a re-minted
 * key is structurally the same, so its hash is too); every other element
 * kind comes through as the slot holds it. */
static const char *
cp_flat_dup(cg_ctype_t ct, cp_slot_t how)
{
    switch (ct) {
    case CT_SET_STRUCT:
        return "velo_cgset_i64_dup";
    case CT_DICT_STRUCT:
        return "velo_cgdict_keyed_dup";
    default:
        return container_dup_fn(
            ct, ct == CT_LIST_I64 && how == CP_SLOT_STR ? CT_STRING : CT_OTHER);
    }
}

/* @ref emit_copy_minted (codegen_copy_internal.h). */
void
emit_copy_minted(cg_t *cg, const struct velo_lang_type *t, cg_copy_mode_t mode)
{
    t = tsubst_resolve(t);
    cp_slot_t how = CP_SLOT_RAW;
    char tok[CG_CNAME_BUF_MAX];
    if (!cp_token(cg, t, mode, tok, sizeof tok) ||
        !cp_slot_of(cg, ctype_of_type(t), t->elem, mode, &how)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a container copy has no minted copy helper");
        return;
    }
    cg_ctype_t ct = ctype_of_type(t);
    const struct velo_lang_type *e = tsubst_resolve(t->elem);
    /* a composite-keyed Dict's keys: their own slots, re-minted first */
    const struct velo_lang_type *k = cp_composite_key(t);
    cp_slot_t khow = CP_SLOT_RAW;
    char ktok[CG_CNAME_BUF_MAX] = "";
    if (k != NULL && (!cp_slot_of(cg, CT_SET_STRUCT, k, mode, &khow) ||
                      !cp_slot_prepare(cg, k, khow, mode, ktok, sizeof ktok))) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a minted copy's composite key could not be copied");
        return;
    }
    char etok[CG_CNAME_BUF_MAX];
    if (!cp_slot_prepare(cg, e, how, mode, etok, sizeof etok)) {
        return;
    }
    const char *ctn = container_c_type(ct);
    const char *dup = cp_flat_dup(ct, how);
    fprintf(cg->out,
            "#ifndef VELO_CGDC_%s\n#define VELO_CGDC_%s 1\n"
            "static inline %s *\nvelo_cgdc_%s(velo_arena_t *velo__a, %s "
            "*velo__s, velo_cgdict_ii *velo__seen)\n{\n"
            "    if (velo__s == NULL) {\n        return NULL;\n    }\n"
            "    %s *velo__hit = (%s *)velo_cgseen_get(velo__seen, velo__s);\n"
            "    if (velo__hit != NULL) {\n        return velo__hit;\n    }\n"
            "    %s *velo__r = (%s *)velo_cgseen_put(velo__a, velo__seen, "
            "velo__s, %s(velo__a, velo__s));\n",
            tok, tok, ctn, tok, ctn, ctn, ctn, ctn, ctn, dup);
    if (k != NULL && khow != CP_SLOT_RAW) {
        cp_emit_slot_loop(cg, "velo__keys", khow, ktok, NULL, k);
    }
    if (how != CP_SLOT_RAW && how != CP_SLOT_STR) {
        cp_emit_slot_loop(cg,
                          ct == CT_LIST_I64 || ct == CT_SET_STRUCT
                              ? "velo__items"
                              : "velo__values",
                          how, etok,
                          how == CP_SLOT_SREC      ? cp_struct_container(cg, e)
                          : how == CP_SLOT_GSTRUCT ? nominal_decl(e)
                                                   : NULL,
                          e);
    }
    fputs("    return velo__r;\n}\n#endif\n", cg->out);
}

/* @ref emit_copy_container_of_struct (codegen_copy_internal.h). */
void
emit_copy_container_of_struct(cg_t *cg, const velo_ast_node_t *es,
                              cg_ctype_t ft)
{
    const char *ctn = container_c_type(ft);
    const char *slots = ft == CT_LIST_I64 ? "velo__items" : "velo__values";
    fprintf(cg->out, "static %s *\n", ctn);
    emit_user_name(cg, container_copy_pfx(ft), es);
    /* The container is itself a graph node: a hit in the
     * shared map is the copy a first path already made (one container
     * however many fields reach it, as the VM's cow_map), and the copy is
     * recorded BEFORE the element loop so a cycle back to it finds the
     * (half-built) copy instead of recursing. */
    fprintf(cg->out,
            VELO_MANGLE_JOINT_INTERNAL
            "rec(velo_arena_t *velo__a, const %s *velo__s, "
            "velo_cgdict_ii *velo__seen)\n{\n"
            "    if (velo__s == NULL) {\n        return NULL;\n    }\n"
            "    %s *velo__hit = (%s *)velo_cgseen_get(velo__seen, velo__s);\n"
            "    if (velo__hit != NULL) {\n        return velo__hit;\n    }\n"
            "    %s *velo__r = (%s *)velo_cgseen_put(velo__a, velo__seen, "
            "velo__s, %s(velo__a, velo__s));\n"
            "    for (int64_t velo__i = 0; velo__i < velo__r->velo__len; "
            "velo__i++) {\n"
            "        velo__r->%s[velo__i] = (int64_t)(uintptr_t)",
            ctn, ctn, ctn, ctn, ctn, container_dup_fn(ft, CT_OTHER), slots);
    emit_copy_cname(cg, es, NULL);
    fputs(VELO_MANGLE_JOINT_INTERNAL "rec(velo__a, (struct ", cg->out);
    emit_user_name(cg, cg->user_prefix, es);
    fprintf(cg->out,
            " *)(uintptr_t)velo__r->%s[velo__i], velo__seen);\n    }\n"
            "    return velo__r;\n}\n\n",
            slots);
}

/* ---- the per-value copy expression ------------------------------------- */

/* The SOURCE of a value copy, spelled `<src_pfx><name>`: a struct field
 * (`velo__src->f`) or a captured env member (`velo__s->velo__env.x`), the
 * identifier through cx_ident so it is mangled exactly as its declaration
 * was; with @p name NULL, @p src_pfx is the whole source expression (a tuple
 * position `velo__t.velo__p0`). cg_copy_value_push spells it as many times as
 * its arm reads it. */
static void
push_src(cg_t *cg, cx_node_t *seq, const char *src_pfx, const char *name,
         uint32_t len)
{
    if (name == NULL) {
        cx_push(cg, seq, cx_textf(cg, "%s", src_pfx));
        return;
    }
    cx_push(cg, seq, cx_text(cg, src_pfx));
    cx_push(cg, seq, cx_ident(cg, name, len));
}

/* @ref cg_copy_value_define (codegen_copy_internal.h). */
void
cg_copy_value_define(cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t != NULL && container_c_type(ctype_of_type(t)) != NULL &&
        !container_crosses_boundary_ok(cg, t) &&
        cg_copy_minted_ok(cg, t, CG_COPY_CROSSING)) {
        emit_copy_minted(cg, t, CG_COPY_CROSSING);
    }
}

/* @ref cg_copy_value_push (codegen_copy_internal.h). Per class:
 *   - a scalar / enum: the value itself; a str: velo_cgstr_dup; a channel
 *     (a struct field the crossing shares, g_chan_field_share): the pointer,
 *     through velo_chan_copy_share (counted inside a channel envelope);
 *   - a struct: velo_cguser_<S>___I___copy[___I___rec] (an `@extern` handle:
 * the raw pointer, byref_copy_kind's ARG_COPY_NONE); a struct a lambda captures
 *     or a struct field holds is a graph node (struct_is_graph_node), so a
 *     threaded caller always has a __rec to thread;
 *   - a sum / protocol: velo_cgproto_copy[__rec]; a List / Dict of one:
 *     velo_cg{list,dict_si,dict_ii}_proto_dup[__rec] (program_needs_proto_copy
 *     emits them);
 *   - a List / Set / Dict of structs: <pfx><S>__rec
 *     (struct_needs_container_copy emits it), a fresh map when not threaded;
 *   - a List / Dict of function values: <container_fn_dup_pfx><m>[___I___rec];
 *     a container no flat dup copies (a nested one, a Dict of str values,
 *     ...): this generator's CROSSING helper velo_cgdc_<token>, which the
 *     caller defines first (cg_copy_value_define); any other container:
 *     container_dup_fn (+ its dtype argument), wrapped in the seen map when
 *     threaded;
 *   - an Array: velo_cgarray_copy[__rec]; a tuple: its shape's
 *     `_copy[__rec]`;
 *   - a function value: velo_cgclosure_copy_<m>[___I___rec].
 * A class with no copy (a handle, a conduit, CT_OTHER) cg_fails loudly: the
 * admissions (struct_decl_boundary_copyable, capture_type_crosses_boundary_ok)
 * never pass one here. */
void
cg_copy_value_push(cg_t *cg, cx_node_t *seq, const struct velo_lang_type *t,
                   cg_ctype_t ct, const char *src_pfx, const char *name,
                   uint32_t len, bool threaded)
{
    const struct velo_lang_type *rt = tsubst_deep(t);
    if (rt == NULL && !ct_is_scalar(ct) && ct != CT_ENUM && ct != CT_CHAN &&
        ct != CT_SHARED && ct != CT_SERVED && ct != CT_STRING) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a by-reference value with no type has no native copy");
        return;
    }
    const char *tail = threaded ? ", velo__seen)" : ")";
    if (ct == CT_CHAN) {
        /* Shared: a copy into a channel envelope counts a reference to it
         * (velo_chan_copy_share is the plain pointer anywhere else). */
        cx_push(cg, seq, cx_text(cg, "velo_chan_copy_share("));
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, ")"));
        return;
    }
    if (ct_is_scalar(ct) || ct == CT_ENUM || ct == CT_SHARED ||
        ct == CT_SERVED || ct == CT_OPTIONAL || ct == CT_FILE ||
        ct == CT_SOCKET) {
        /* A File / Socket is only ever carried here by a refusal-capable
         * struct (struct_decl_refusal_capable): its check ran first, so the
         * copy is reached with no handle held and the field is inert. */
        push_src(cg, seq, src_pfx, name, len);
        return;
    }
    if (ct == CT_STRING) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_dup(velo__arena, "));
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, ")"));
        return;
    }
    if (ct == CT_STRUCT) {
        const velo_ast_node_t *sd = nominal_decl(rt);
        if (sd == NULL || struct_is_extern_handle(sd)) {
            push_src(cg, seq, src_pfx, name, len);
            return;
        }
        bool generic = struct_decl_is_generic(sd);
        bool rec = struct_is_graph_node_inst(cg, sd, generic ? rt : NULL);
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_copy_cname, sd->mod_id, sd, NULL, rt,
                             0, NULL));
        if (rec) {
            cx_push(
                cg, seq,
                cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec(velo__arena, "));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(
                cg, seq,
                cx_text(cg, threaded
                                ? ", velo__seen)"
                                : ", velo_cgdict_ii_new(velo__arena, (const "
                                  "int64_t *)0, (const int64_t *)0, 0))"));
        } else {
            cx_push(cg, seq, cx_text(cg, "(velo__arena, "));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        return;
    }
    if (ct == CT_SUM || ct == CT_PROTOCOL) {
        cx_push(cg, seq,
                cx_text(cg, threaded ? "velo_cgproto_copy__rec(velo__arena, "
                                     : "velo_cgproto_copy(velo__arena, "));
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, tail));
        return;
    }
    if (ct == CT_FUNC) {
        cx_push(cg, seq,
                cx_textf(cg, "velo_cgclosure_copy_%s%s(velo__arena, ",
                         fn_mangle_of(cg, rt),
                         threaded ? VELO_MANGLE_JOINT_INTERNAL "rec" : ""));
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, tail));
        return;
    }
    if (ct == CT_TUPLE) {
        /* The shape's name is streamed, not buffered: a deeply nested tuple's
         * name outgrows CG_CNAME_BUF_MAX. */
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_tup_cname, 0, NULL, NULL, rt, CT_TUPLE,
                             NULL));
        cx_push(cg, seq,
                cx_text(cg, threaded ? VELO_MANGLE_JOINT_INTERNAL
                                "copy" VELO_MANGLE_JOINT_INTERNAL
                                "rec(velo__arena, "
                                     : VELO_MANGLE_JOINT_INTERNAL
                                "copy(velo__arena, "));
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, tail));
        return;
    }
    if (type_crosses_by_aligned_copy(rt)) {
        const char *dt = cg_array_dtype_name(rt);
        if (dt == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "an Array capture could not be named natively");
            return;
        }
        /* Threaded: the copy keyed by the source
         * descriptor in the caller's map, so an array reached twice in one
         * copy stays one, as the VM's cow_map keeps it. */
        cx_push(cg, seq,
                cx_textf(cg,
                         threaded ? "velo_cgarray_copy__rec(velo__arena, "
                                    "VELO_DTYPE_%s, "
                                  : "velo_cgarray_copy(velo__arena, "
                                    "VELO_DTYPE_%s, ",
                         dt));
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, tail));
        return;
    }
    if (container_c_type(ct) != NULL) {
        char ncname[CG_CNAME_BUF_MAX];
        if (!container_crosses_boundary_ok(cg, rt) &&
            cg_copy_minted_name(cg, rt, CG_COPY_CROSSING, ncname,
                                sizeof ncname)) {
            /* A container no flat dup copies (a NESTED container; a Dict of str
             * values, a container of containers of structs): the minted copy
             * generator's CROSSING helper (emit_copy_helpers /
             * emit_closure_helpers define it ahead of the closure helpers),
             * threading the caller's seen-map. */
            cx_push(
                cg, seq,
                cx_textf(cg, "%s(velo__arena, ",
                         cx_intern(cg, ncname, (uint32_t)strlen(ncname) + 1)));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq,
                    cx_text(cg, threaded ? ", velo__seen)"
                                         : ", velo_cgdict_ii_new(velo__arena, "
                                           "(const int64_t *)0, (const int64_t "
                                           "*)0, 0))"));
            return;
        }
        cg_ctype_t et = container_elem_ctype_of(rt);
        const velo_ast_node_t *es = container_elem_struct_of(rt);
        if ((ct == CT_LIST_I64 || ct == CT_DICT_SI || ct == CT_DICT_II) &&
            container_elem_is_cgproto(rt)) {
            /* A List / Dict of sums: the per-value re-mint, one
             * family (velo_cg{list,dict_si,dict_ii}_proto_dup[__rec]). */
            cx_push(cg, seq,
                    cx_textf(
                        cg,
                        threaded ? "%s__rec(velo__arena, " : "%s(velo__arena, ",
                        container_dup_fn(ct, container_elem_ctype_of(rt))));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq, cx_text(cg, tail));
            return;
        }
        if (rt != NULL && container_elem_is_fn(rt)) {
            cx_push(cg, seq,
                    cx_textf(cg, "%s%s%s(velo__arena, ",
                             container_fn_dup_pfx(ct),
                             fn_mangle_of(cg, rt->elem),
                             threaded ? VELO_MANGLE_JOINT_INTERNAL "rec" : ""));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq, cx_text(cg, tail));
            return;
        }
        if (es != NULL && container_copy_pfx(ct) != NULL) {
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_user_name_pfx, es->mod_id, es,
                                 container_copy_pfx(ct), NULL, 0, NULL));
            cx_push(
                cg, seq,
                cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec(velo__arena, "));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(
                cg, seq,
                cx_text(cg, threaded
                                ? ", velo__seen)"
                                : ", velo_cgdict_ii_new(velo__arena, (const "
                                  "int64_t *)0, (const int64_t *)0, 0))"));
            return;
        }
        const char *dup = container_dup_fn(ct, et);
        const char *cdt = container_dup_dtype_name(rt);
        if (container_c_type(et) != NULL) {
            /* A container of containers: the flat dup would share every
             * inner container with the source arena. */
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a nested container has no native copy helper");
            return;
        }
        if (dup == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a container capture has no native boundary copy");
            return;
        }
        if (threaded) {
            /* ONE copy per source container, so two captures of one List
             * stay one: the dup is wrapped in the seen-map the record copy
             * threads, keyed by the source pointer as a struct copy is
             * (velo_cgseen_get / _put, cgobj.h). The source is read four times:
             * a plain member read. A NULL source stays NULL, never recorded. */
            const char *ctn = container_c_type(ct);
            cx_push(cg, seq, cx_text(cg, "("));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq,
                    cx_text(cg, " == NULL ? NULL : velo_cgseen_get("
                                "velo__seen, "));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq,
                    cx_textf(cg,
                             ") != NULL ? (%s *)velo_cgseen_get("
                             "velo__seen, ",
                             ctn));
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq,
                    cx_textf(cg,
                             ") : (%s *)velo_cgseen_put(velo__arena, "
                             "velo__seen, ",
                             ctn));
            push_src(cg, seq, src_pfx, name, len);
            /* An ARRAY-element container's dup has a `__rec` twin (cgarray.h)
             * taking the SAME map, so an array shared between an element and
             * another member copies once. */
            cx_push(cg, seq,
                    cx_textf(cg,
                             cdt != NULL ? ", %s__rec(velo__arena, "
                                         : ", %s(velo__arena, ",
                             dup));
            if (cdt != NULL) {
                cx_push(cg, seq, cx_textf(cg, "VELO_DTYPE_%s, ", cdt));
            }
            push_src(cg, seq, src_pfx, name, len);
            cx_push(cg, seq,
                    cx_text(cg, cdt != NULL ? ", velo__seen)))" : ")))"));
            return;
        }
        cx_push(cg, seq, cx_textf(cg, "%s(velo__arena, ", dup));
        if (cdt != NULL) {
            cx_push(cg, seq, cx_textf(cg, "VELO_DTYPE_%s, ", cdt));
        }
        push_src(cg, seq, src_pfx, name, len);
        cx_push(cg, seq, cx_text(cg, ")"));
        return;
    }
    cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
            "a captured value of this type has no native boundary copy");
}

/* ---- which shapes a program mints at program level ---------------------- */

/* A visitor over (shape, mode) pairs; true stops the walk. */
typedef bool (*cp_visit_fn)(const cg_t *cg, const struct velo_lang_type *t,
                            cg_copy_mode_t mode, const void *ctx);

typedef struct {
    cp_visit_fn visit;
    const void *ctx;
} cp_walk_t;

/* program_deepcopies' predicate: every `.deepcopy()` receiver the generator
 * mints, DEEP. */
static bool
cp_walk_deepcopy(const cg_t *cg, const struct velo_lang_type *t,
                 const void *ctx)
{
    const cp_walk_t *w = (const cp_walk_t *)ctx;
    t = tsubst_resolve(t);
    /* the admission's order (cg_container_copy_kind): a flat dup first */
    return t != NULL && !container_crosses_boundary_ok(cg, t) &&
           cg_copy_minted_ok(cg, t, CG_COPY_DEEP) &&
           w->visit(cg, t, CG_COPY_DEEP, w->ctx);
}

/* A CROSSING candidate @p t: minted only when the flat boundary copy
 * declines it (a shape the flat dup copies keeps that dup --
 * cg_container_copy_kind, codegen_cross.c), so a program whose crossings all
 * copy flat mints nothing new. */
static bool
cp_walk_crossing(const cg_t *cg, const struct velo_lang_type *t,
                 const cp_walk_t *w)
{
    t = tsubst_resolve(t);
    return t != NULL && cp_is_container(t) &&
           !container_crosses_boundary_ok(cg, t) &&
           cg_copy_minted_ok(cg, t, CG_COPY_CROSSING) &&
           w->visit(cg, t, CG_COPY_CROSSING, w->ctx);
}

/* program_any_lambda_capture's predicate: a crossing closure's capture
 * (cg_copy_value_push copies it at every crossing of the record). */
static bool
cp_walk_capture(const cg_t *cg, const struct velo_lang_type *t, const void *ctx)
{
    return cp_walk_crossing(cg, t, (const cp_walk_t *)ctx);
}

/* A recorded program-level candidate (cg->copy_shapes): what kind of site,
 * and its UNRESOLVED type (DEEP, CAPTURE, CHAN) or declaration (SIG). */
typedef enum {
    CP_E_DEEP,    /* a `.deepcopy()` receiver's type */
    CP_E_CAPTURE, /* a lambda capture's type */
    CP_E_SIG,     /* a task / method decl: its signature, when async */
    CP_E_CHAN     /* a node's type that is (or may resolve to) a Chan */
} cp_entry_kind_t;

typedef struct {
    cp_entry_kind_t kind;
    const struct velo_lang_type *t;
    const velo_ast_node_t *d;
} cp_entry_t;

struct cg_copy_shapes {
    cp_entry_t *e;
    size_t n;
};

/* The sink cg_copy_shapes_build records into: counting when @p e is NULL. */
typedef struct {
    cp_entry_t *e;
    size_t *n;
} cp_sink_t;

static void
cp_record(const cp_sink_t *k, cp_entry_kind_t kind,
          const struct velo_lang_type *t, const velo_ast_node_t *d)
{
    if (k->e != NULL) {
        k->e[*k->n] = (cp_entry_t){kind, t, d};
    }
    (*k->n)++;
}

/* A `Chan[T]` a node's type carries: its element, and a request channel's
 * (`Chan[Req, Resp]`) reply type (its `key`: a `reply` copies its value as a
 * send does). */
static bool
cp_visit_chan(const cg_t *cg, const struct velo_lang_type *t,
              const cp_walk_t *w)
{
    const struct velo_lang_type *rt = tsubst_resolve(t);
    return rt != NULL && rt->kind == VELO_LT_CHAN &&
           (cp_walk_crossing(cg, rt->elem, w) ||
            (rt->key != NULL && cp_walk_crossing(cg, rt->key, w)));
}

static velo_ast_visit_t
cp_record_chans_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->rtype != NULL &&
        (n->rtype->kind == VELO_LT_CHAN || n->rtype->kind == VELO_LT_VAR)) {
        cp_record((const cp_sink_t *)ctx, CP_E_CHAN, n->rtype, NULL);
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Every node of @p n's subtree whose type is a Chan, or a type variable that
 * may resolve to one under a later binding. */
static void
cp_record_chans(const velo_ast_node_t *n, const cp_sink_t *k)
{
    (void)velo_ast_visit(n, cp_record_chans_visit, (void *)k);
}

/* The signature of an ASYNC function @p d (a spawned / awaited / sync-call-
 * to-async task or method): every parameter (spawn / hidden-spawn argument)
 * and the result (await). A sync function's signature crosses nothing. */
static bool
cp_walk_sig(const cg_t *cg, const velo_ast_node_t *d, const cp_walk_t *w)
{
    if (d->kind != VELO_AST_TASK_DECL || !task_needs_async_lowering(cg, d)) {
        return false;
    }
    for (size_t j = 0; j < d->items.count; j++) {
        const velo_ast_node_t *p = d->items.items[j];
        if (p->kind == VELO_AST_PARAM && cp_walk_crossing(cg, p->rtype, w)) {
            return true;
        }
    }
    return cp_walk_crossing(cg, task_ret_type(d), w);
}

static bool
cp_record_deep(const cg_t *cg, const struct velo_lang_type *t, const void *ctx)
{
    (void)cg;
    cp_record((const cp_sink_t *)ctx, CP_E_DEEP, t, NULL);
    return false;
}

static bool
cp_record_capture(const cg_t *cg, const struct velo_lang_type *t,
                  const void *ctx)
{
    (void)cg;
    cp_record((const cp_sink_t *)ctx, CP_E_CAPTURE, t, NULL);
    return false;
}

/* Record every candidate, in the order the shapes are first met: each
 * `.deepcopy()` receiver, each capture, then per declaration its async
 * signature(s) and channel-typed nodes. */
static void
cp_record_all(const cg_t *cg, const cp_sink_t *k)
{
    (void)program_deepcopies(cg, cp_record_deep, k);
    (void)program_any_lambda_capture(cg, cp_record_capture, k);
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            cp_record(k, CP_E_SIG, NULL, d);
            cp_record_chans(d, k);
        } else if (d->kind == VELO_AST_STRUCT_DECL ||
                   d->kind == VELO_AST_ENUM_DECL) {
            cp_record_chans(d, k);
            for (size_t m = 0; d->b != NULL && m < d->b->items.count; m++) {
                cp_record(k, CP_E_SIG, NULL, d->b->items.items[m]);
            }
        }
    }
}

/* @ref cg_copy_shapes_build (codegen_copy_internal.h). */
void
cg_copy_shapes_build(cg_t *cg)
{
    /* Recorded unresolved, so under no binding: every query resolves. */
    tsubst_assert_unbound();
    size_t n = 0;
    cp_record_all(cg, &(const cp_sink_t){NULL, &n});
    struct cg_copy_shapes *c = velo_arena_alloc(&cg->cx_arena, sizeof *c);
    cp_entry_t *e =
        n > 0 ? velo_arena_alloc(&cg->cx_arena, n * sizeof e[0]) : NULL;
    if (c == NULL || (n > 0 && e == NULL)) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED, "out of memory");
        return;
    }
    size_t filled = 0;
    cp_record_all(cg, &(const cp_sink_t){e, &filled});
    assert(filled == n && "the fill pass recorded what the count pass did");
    c->e = e;
    c->n = filled;
    cg->copy_shapes = c;
}

/* Visit the recorded candidates @p e[0..n) in order; true on a hit. */
static bool
cp_visit_entries(const cg_t *cg, const cp_entry_t *e, size_t n,
                 const cp_walk_t *w)
{
    for (size_t i = 0; e != NULL && i < n; i++) {
        const cp_entry_t *x = &e[i];
        bool hit = false;
        switch (x->kind) {
        case CP_E_DEEP:
            hit = cp_walk_deepcopy(cg, tsubst_resolve(x->t), w);
            break;
        case CP_E_CAPTURE:
            hit = cp_walk_capture(cg, tsubst_resolve(x->t), w);
            break;
        case CP_E_SIG:
            hit = cp_walk_sig(cg, x->d, w);
            break;
        case CP_E_CHAN:
            hit = cp_visit_chan(cg, x->t, w);
            break;
        }
        if (hit) {
            return true;
        }
    }
    return false;
}

/* Visit every (shape, mode) the program-level helpers cover: each
 * `.deepcopy()` receiver (DEEP), and each container a lambda capture, an
 * async signature or a channel carries that the flat dup declines
 * (CROSSING). Over-latching like program_deepcopies (a dead `static
 * inline`, never a missing one). A tuple position emits its own (leaf-only)
 * helpers on demand, and so does a capture (`#ifndef`-guarded). Before
 * cg_copy_shapes_build there is no list: record into a scratch one first. */
static bool
program_copy_shapes(const cg_t *cg, cp_visit_fn visit, const void *ctx)
{
    const cp_walk_t w = {visit, ctx};
    const struct cg_copy_shapes *c = cg->copy_shapes;
    if (c != NULL) {
        return cp_visit_entries(cg, c->e, c->n, &w);
    }
    size_t n = 0;
    cp_record_all(cg, &(const cp_sink_t){NULL, &n});
    cp_entry_t *e = n > 0 ? malloc(n * sizeof e[0]) : NULL;
    if (n > 0 && e == NULL) {
        return true; /* out of memory: a hit, so a helper is over-latched */
    }
    size_t filled = 0;
    cp_record_all(cg, &(const cp_sink_t){e, &filled});
    bool hit = cp_visit_entries(cg, e, filled, &w);
    free(e);
    return hit;
}

/* Does tuple @p e, nested tuples included, hold struct @p es in a position?
 * A pure type walk: over-answering costs one map lookup per copy. */
static bool
cp_tuple_reaches_struct(const struct velo_lang_type *e,
                        const velo_ast_node_t *es)
{
    for (uint32_t i = 0; i < e->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(e->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        if ((pct == CT_STRUCT && nominal_decl(pos) == es) ||
            (pct == CT_TUPLE && pos->elem == NULL && pos->elems != NULL &&
             cp_tuple_reaches_struct(pos, es))) {
            return true;
        }
    }
    return false;
}

/* @ref cg_copy_tuple_is_leaf (codegen_copy_internal.h). */
bool
cg_copy_tuple_is_leaf(const struct velo_lang_type *t)
{
    return cp_flat_tuple(tsubst_resolve(t));
}

/* @ref cg_copy_tuple_reaches_cgproto (codegen_copy_internal.h). */
bool
cg_copy_tuple_reaches_cgproto(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || t->kind != VELO_LT_TUPLE || t->elems == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
        if (pos == NULL || pos->kind == VELO_LT_VAR ||
            (ct_is_cgproto(ctype_of_type(pos)) &&
             cgproto_elem_type_crosses_boundary_ok(cg, pos)) ||
            cg_copy_tuple_reaches_cgproto(cg, pos)) {
            return true;
        }
    }
    return false;
}

/* Does minted shape @p t (in @p mode), at any depth, hold a container of
 * structs @p es of kind @p ft (CT_OTHER: any kind)? */
static bool
cp_shape_reaches_struct(const cg_t *cg, const struct velo_lang_type *t,
                        cg_copy_mode_t mode, const velo_ast_node_t *es,
                        cg_ctype_t ft)
{
    t = tsubst_resolve(t);
    cp_slot_t how;
    if (!cp_is_container(t) ||
        !cp_slot_of(cg, ctype_of_type(t), t->elem, mode, &how)) {
        return false;
    }
    const struct velo_lang_type *e = tsubst_resolve(t->elem);
    if (how == CP_SLOT_NEST) {
        return cp_shape_reaches_struct(cg, e, mode, es, ft);
    }
    if (how == CP_SLOT_TUP) {
        /* A struct in a tuple slot is copied by the shape's
         * `___I___copy___I___rec` through its own `__rec` (a graph node), no
         * container helper. */
        return ft == CT_OTHER && cp_tuple_reaches_struct(e, es);
    }
    if (how == CP_SLOT_GSTRUCT) {
        return ft == CT_OTHER && nominal_decl(e) == es;
    }
    return how == CP_SLOT_SREC && cp_struct_container(cg, e) == es &&
           (ft == CT_OTHER || ctype_of_type(e) == ft);
}

typedef struct {
    const velo_ast_node_t *es;
    cg_ctype_t ft;
} cp_struct_key_t;

static bool
cp_visit_reaches(const cg_t *cg, const struct velo_lang_type *t,
                 cg_copy_mode_t mode, const void *ctx)
{
    const cp_struct_key_t *k = (const cp_struct_key_t *)ctx;
    return cp_shape_reaches_struct(cg, t, mode, k->es, k->ft);
}

/* @ref program_copy_minted_reaches_struct (codegen_copy_internal.h). */
bool
program_copy_minted_reaches_struct(const cg_t *cg, const velo_ast_node_t *es,
                                   cg_ctype_t ft)
{
    const cp_struct_key_t k = {es, ft};
    return program_copy_shapes(cg, cp_visit_reaches, &k);
}

/* Does minted shape @p t (in @p mode) hold a sum / protocol slot at any
 * depth, so its helper names velo_cgproto_copy__rec? */
static bool
cp_shape_reaches_cgproto(const cg_t *cg, const struct velo_lang_type *t,
                         cg_copy_mode_t mode, const void *ctx)
{
    (void)ctx;
    t = tsubst_resolve(t);
    cp_slot_t how;
    if (!cp_is_container(t) ||
        !cp_slot_of(cg, ctype_of_type(t), t->elem, mode, &how)) {
        return false;
    }
    if (how == CP_SLOT_NEST) {
        return cp_shape_reaches_cgproto(cg, t->elem, mode, NULL);
    }
    return how == CP_SLOT_PROTO;
}

/* @ref cg_copy_minted_reaches_cgproto (codegen_copy_internal.h). */
bool
cg_copy_minted_reaches_cgproto(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    return t != NULL && cp_is_container(t) &&
           !container_crosses_boundary_ok(cg, t) &&
           cp_shape_reaches_cgproto(cg, t, CG_COPY_CROSSING, NULL);
}

/* @ref program_copy_minted_reaches_cgproto (codegen_copy_internal.h). */
bool
program_copy_minted_reaches_cgproto(const cg_t *cg)
{
    return program_copy_shapes(cg, cp_shape_reaches_cgproto, NULL);
}

/* The distinct (shape, mode) pairs program_copy_shapes visits. The visitor
 * sees `const cg_t *` and a `const void *` context, so the collection state
 * rides in a const struct of pointers to the caller's own mutable storage,
 * and the emission happens after the walk. (The overflow path is unpinned:
 * 64 distinct shapes in one program.) */
#define CP_MAX_SHAPES 64

typedef struct {
    const struct velo_lang_type **types;
    cg_copy_mode_t *modes;
    char (*toks)[CG_CNAME_BUF_MAX];
    int *n;
    bool *overflow;
} cp_collect_t;

/* Record a shape once per C-distinct body and return false so the walk goes
 * on to every shape. */
static bool
cp_visit_collect(const cg_t *cg, const struct velo_lang_type *t,
                 cg_copy_mode_t mode, const void *ctx)
{
    const cp_collect_t *c = (const cp_collect_t *)ctx;
    char tok[CG_CNAME_BUF_MAX];
    if (!cp_token(cg, t, mode, tok, sizeof tok)) {
        return false;
    }
    for (int i = 0; i < *c->n; i++) {
        if (strcmp(c->toks[i], tok) == 0) {
            return false;
        }
    }
    if (*c->n >= CP_MAX_SHAPES) {
        *c->overflow = true;
        return false;
    }
    c->types[*c->n] = t;
    c->modes[*c->n] = mode;
    memcpy(c->toks[*c->n], tok, strlen(tok) + 1);
    (*c->n)++;
    return false;
}

/* @ref emit_copy_helpers (codegen_copy_internal.h). */
void
emit_copy_helpers(cg_t *cg)
{
    const struct velo_lang_type *types[CP_MAX_SHAPES];
    cg_copy_mode_t modes[CP_MAX_SHAPES];
    char toks[CP_MAX_SHAPES][CG_CNAME_BUF_MAX];
    int n = 0;
    bool overflow = false;
    const cp_collect_t c = {types, modes, toks, &n, &overflow};
    (void)program_copy_shapes(cg, cp_visit_collect, &c);
    if (overflow) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "too many distinct minted container copy shapes");
        return;
    }
    for (int i = 0; i < n && !cg->failed; i++) {
        emit_copy_minted(cg, types[i], modes[i]);
    }
}
