/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_eq.inc -- structural `==` / `in` by static kind.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* STRUCTURAL `==` / `in` BY STATIC KIND (docs/vm-debox-design.md
 * §R1 row 2): every compare below is decided by the operands' STATIC kinds --
 * an opcode arg (the key's rtype, a list's element type), an equality
 * descriptor (eq_desc_of, compiler.c) or a container's stamp -- never by a
 * value tag. A value of static kind K holds K's payload: a container load
 * decodes by its stamp (slot.h), a cell slot hands back the whole value. */

/* An int-represented static kind: its payload is an int64 (a bool's is
 * `.as.b`, eq_int_payload). */
static bool
eq_kind_is_int(velo_lang_type_kind_t k)
{
    return k == VELO_LT_INT || k == VELO_LT_BOOL || k == VELO_LT_ENUM ||
           k == VELO_LT_CHAR;
}

/* @p v's int payload by its static kind @p k (eq_kind_is_int): a bool is its
 * 0/1 (Python's bool-is-int), every other int-like kind is `.as.i`. */
static int64_t
eq_int_payload(velo_lang_value_t v, velo_lang_type_kind_t k)
{
    return k == VELO_LT_BOOL ? (v.as.b ? 1 : 0) : v.as.i;
}

/* Scalar equality of @p a (static kind @p ak) and @p b (@p bk). Two int-like
 * values compare as int64, EXACTLY -- never as double, or a pair past 2^53
 * (`[2**53] == [2**53 + 1]`) would round together and disagree with the C
 * backend's int64 compare. A float on either side widens both to double
 * (DEC-548-3: `1 in [1.0]`; NaN is unequal to everything, itself included).
 * Strings and bytes compare by bytes. Any other pair (a kind no checked
 * `==`/`in` reaches) is unequal. */
static bool
eq_scalar(velo_lang_value_t a, velo_lang_type_kind_t ak, velo_lang_value_t b,
          velo_lang_type_kind_t bk)
{
    bool a_int = eq_kind_is_int(ak);
    bool b_int = eq_kind_is_int(bk);
    if (a_int && b_int) {
        return eq_int_payload(a, ak) == eq_int_payload(b, bk);
    }
    if ((a_int || ak == VELO_LT_FLOAT) && (b_int || bk == VELO_LT_FLOAT)) {
        double ad = a_int ? (double)eq_int_payload(a, ak) : a.as.f;
        double bd = b_int ? (double)eq_int_payload(b, bk) : b.as.f;
        return ad == bd;
    }
    if ((ak == VELO_LT_STRING || ak == VELO_LT_BYTES) &&
        (bk == VELO_LT_STRING || bk == VELO_LT_BYTES)) {
        if (a.as.str == NULL || b.as.str == NULL) {
            return a.as.str == b.as.str;
        }
        return velo_cgstr_span_eq(velo_lang_str_bytes(a.as.str),
                                  (int64_t)velo_lang_str_len(a.as.str),
                                  velo_lang_str_bytes(b.as.str),
                                  (int64_t)velo_lang_str_len(b.as.str));
    }
    return false;
}

/* The static kind a structural walk reads a value by: the descriptor's own
 * kind, which the compiler resolves at EVERY level of an equality descriptor
 * (eq_desc_of). There is no fallback to the enclosing container's stamp any
 * more: that edge was measured dead -- no program of the corpus
 * (5846 programs, VM and --emit-c) and no test of the suite reaches it -- so
 * an unresolved level is a Debug abort, and a Release build compares by
 * identity (value_equal's default arm), as it does for any stray kind. */
static velo_lang_type_kind_t
eq_kind_of(const velo_lang_render_desc_t *d)
{
    assert(d != NULL && d->velo__kind != VELO_LT_ANY &&
           d->velo__kind != VELO_LT_VAR);
    return d != NULL ? d->velo__kind : VELO_LT_ANY;
}

/* `key in xs`, OP_IN's list arm (@p key bool-normalised by the op; @p kk is
 * its STATIC kind, OP_IN's arg). A uniform scalar or str stamp is decided by
 * the codec over the slots (velo_lang_list_scalar_contains:
 * an int list compares EXACTLY, as native's velo_cgset_contains). Any
 * other list scans element-wise, each element read by its slot's stamp
 * (velo_lang_list_slot_kind) -- in a checked program only the `[]` literal's
 * `any` stamp gets here, and that list is empty. */
static bool
list_contains(const struct velo_lang_list *xs, velo_lang_value_t key,
              velo_lang_type_kind_t kk)
{
    if (kk == VELO_LT_BOOL) {
        kk = VELO_LT_INT; /* the op normalised the key to its 0/1 int */
    }
    bool found = false;
    if (velo_lang_list_scalar_contains(xs, key, kk, &found)) {
        return found;
    }
    for (size_t i = 0; i < velo_lang_list_len(xs) && !found; i++) {
        found = eq_scalar(key, kk, velo_lang_list_get_payload(xs, i),
                          velo_lang_list_slot_kind(xs, i));
    }
    return found;
}

/* Two by-value `T | None` cells of payload kind @p pk: equal when both are
 * None, or both present with equal payloads. The one copy (EQ_OPT and a
 * container's optional element). */
static bool
eq_opt_cells(velo_lang_cell_t a, velo_lang_cell_t b, velo_lang_type_kind_t pk)
{
    bool a_none = VELO_LANG_CELL_TAG_READ(a) == VELO_LANG_NONE;
    bool b_none = VELO_LANG_CELL_TAG_READ(b) == VELO_LANG_NONE;
    if (a_none || b_none) {
        return a_none == b_none;
    }
    return eq_scalar(
        velo_lang_slot_value(velo_lang_cell_narrow_slot(a, pk), pk), pk,
        velo_lang_slot_value(velo_lang_cell_narrow_slot(b, pk), pk), pk);
}

/* Structural value equality, driving container `==`/`!=` (VELO_OP_EQ_VALUE):
 * scalars by value (eq_scalar), strings by bytes, list/tuple element-wise, a
 * set by same-size + membership, a dict by same-size + each key mapping to an
 * equal value. Recurses for a nested container. @p d is the operands'
 * EQUALITY descriptor (eq_desc_of: the checker admits `==` only between two
 * of one value_eq_ok type, so one descriptor serves both sides). No value
 * tag is read. An optional element is read as its cell (eq_opt_cells); no
 * struct/func element reaches here (value_eq_ok); a stray kind falls back to
 * identity. */
static bool
value_equal(velo_lang_value_t a, velo_lang_value_t b,
            const velo_lang_render_desc_t *d)
{
    velo_lang_type_kind_t k = eq_kind_of(d);
    switch (k) {
    case VELO_LT_INT:
    case VELO_LT_BOOL:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_FLOAT:
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return eq_scalar(a, k, b, k);
    case VELO_LT_LIST:
    case VELO_LT_TUPLE: {
        const struct velo_lang_list *la = a.as.list;
        const struct velo_lang_list *lb = b.as.list;
        bool eq;
        if (velo_lang_list_scalar_eq(la, lb, &eq)) {
            /* One scalar stamp on both: the slots decide, by the shared core.
             */
            return eq;
        }
        if (velo_lang_list_len(la) != velo_lang_list_len(lb)) {
            return false;
        }
        for (size_t i = 0; i < velo_lang_list_len(la); i++) {
            /* A heterogeneous tuple's position i has its own descriptor;
             * a list or uniform tuple shares the element's. */
            const velo_lang_render_desc_t *ed =
                d == NULL ? NULL
                : (d->velo__elems != NULL && i < d->velo__nelems)
                    ? d->velo__elems[i]
                    : d->velo__elem;
            if (ed != NULL && ed->velo__kind == VELO_LT_OPTIONAL) {
                /* the payload alone would read an absent cell as 0 */
                if (!eq_opt_cells(velo_lang_list_get_cell(la, i),
                                  velo_lang_list_get_cell(lb, i),
                                  eq_kind_of(ed->velo__elem))) {
                    return false;
                }
                continue;
            }
            if (!value_equal(velo_lang_list_get_payload(la, i),
                             velo_lang_list_get_payload(lb, i), ed)) {
                return false;
            }
        }
        return true;
    }
    case VELO_LT_SET: {
        const struct velo_lang_set *sa = a.as.set;
        if (velo_lang_set_count(sa) != velo_lang_set_count(b.as.set)) {
            return false;
        }
        /* equal size + every element of a present in b => equal sets. Each
         * probe reuses a's CACHED hash (no __hash__ on a stored
         * entry). The checker admits `==` only on SCALAR sets (a struct set
         * has no `==`, README "Sets"), so no dunder record is passed: a
         * struct-element probe here would fault (compare unequal), never
         * run user code. */
        for (size_t i = 0; i < velo_lang_set_count(sa); i++) {
            if (!velo_lang_set_contains_hashed(
                    b.as.set, velo_lang_set_elem_at(sa, i),
                    velo_lang_set_hash_at(sa, i), NULL)) {
                return false;
            }
        }
        return true;
    }
    case VELO_LT_DICT: {
        const struct velo_lang_dict *da = a.as.dict;
        struct velo_lang_dict *db = b.as.dict;
        if (velo_lang_dict_count(da) != velo_lang_dict_count(db)) {
            return false;
        }
        /* Scalar keys only, as the set arm above. */
        for (size_t i = 0; i < velo_lang_dict_count(da); i++) {
            ptrdiff_t j =
                velo_lang_dict_find_hashed(db, velo_lang_dict_key_at(da, i),
                                           velo_lang_dict_hash_at(da, i), NULL);
            const velo_lang_render_desc_t *vd =
                d == NULL ? NULL : d->velo__elem;
            if (j < 0) {
                return false;
            }
            if (vd != NULL && vd->velo__kind == VELO_LT_OPTIONAL) {
                if (!eq_opt_cells(velo_lang_dict_value_cell_at(da, i),
                                  velo_lang_dict_value_cell_at(db, (size_t)j),
                                  eq_kind_of(vd->velo__elem))) {
                    return false;
                }
                continue;
            }
            if (!value_equal(velo_lang_dict_value_payload_at(da, i),
                             velo_lang_dict_value_payload_at(db, (size_t)j),
                             vd)) {
                return false;
            }
        }
        return true;
    }
    default:
        /* Unreached: value_eq_ok admits no other kind (a struct, func or
         * cell element). Identity, the pre-S3b floor for a stray reference. */
        return a.as.strct == b.as.strct;
    }
}

/* Byte-lexicographic comparison: the ONE copy lives in string.h
 * (velo_lang_str_cmp) since DG3 gave the min/max native the same need;
 * the opcode sites call it directly. */
