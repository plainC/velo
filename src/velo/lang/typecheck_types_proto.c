/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_types_proto.c
 * @brief Checker: hashability, channel element rules, protocol satisfaction and
 * the type join.
 *
 * method lookup, hashable keys and set elements, the channel element
 * boundary rule, protocol satisfaction and the receiver hint, and the type
 * join the literal folds use.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_fold.h" /* velo_ast_fold_int */
#include "velo/lang/crossing.h" /* the E7 cells (chan_elem_boundary_ok) */
#include "velo/lang/meta.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_internal.h"

/* A FUNC_TYPE's `mut` positions: -1 (none written) and 0 are the same. */
static int32_t
func_type_mut_bits(const velo_ast_node_t *t)
{
    return t->aux < 0 ? 0 : t->aux;
}

/* Do two parameter/return type annotations name the same type? Compared by
 * lexeme (nominal) through the whole annotation: a named type's arguments,
 * an optional's inner type, a function type's parameters, return, `mut`
 * positions and effects, the `shared`/`served` qualifier, and a constant
 * argument by its folded value (one that does not fold by its shape and
 * operators). A dotted
 * type's module qualifier (a TYPE's `a`) is not compared: the type's own
 * name is. A NULL annotation (e.g. `self`, or an omitted return) matches
 * only a NULL annotation. Used for structural protocol satisfaction
 * without needing full type resolution. */
static bool
annotation_eq(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    /* `T ! E1 | E2` carries no text of its own: the value type and the same
     * set of errors, in any order (the union is a set: errunion_sum_decl
     * mints one decl for either spelling). */
    if (a->kind == VELO_AST_ERRUNION_TYPE ||
        b->kind == VELO_AST_ERRUNION_TYPE) {
        if (a->kind != b->kind || a->items.count != b->items.count ||
            !annotation_eq(a->a, b->a)) {
            return false;
        }
        for (size_t i = 0; i < a->items.count; i++) {
            bool found = false;
            for (size_t j = 0; j < b->items.count && !found; j++) {
                found = annotation_eq(a->items.items[i], b->items.items[j]);
            }
            if (!found) {
                return false;
            }
        }
        return true;
    }
    /* A constant type argument (`Array[F32, 4 + 4]`) is its value. */
    int64_t va = 0;
    int64_t vb = 0;
    if (velo_ast_fold_int(a, NULL, &va) == VELO_AST_FOLD_OK &&
        velo_ast_fold_int(b, NULL, &vb) == VELO_AST_FOLD_OK) {
        return va == vb;
    }
    if (a->kind != b->kind || a->op != b->op || a->text_len != b->text_len ||
        (a->text_len > 0 && memcmp(a->text, b->text, a->text_len) != 0) ||
        a->items.count != b->items.count) {
        return false;
    }
    if (a->kind == VELO_AST_TYPE &&
        (a->flag != b->flag || a->ival != b->ival)) {
        return false; /* `shared` / `served` */
    }
    if (a->kind == VELO_AST_FUNC_TYPE &&
        (func_type_mut_bits(a) != func_type_mut_bits(b) ||
         a->ival != b->ival)) {
        return false;
    }
    for (size_t i = 0; i < a->items.count; i++) {
        if (!annotation_eq(a->items.items[i], b->items.items[i])) {
            return false;
        }
    }
    return (a->kind == VELO_AST_TYPE || annotation_eq(a->a, b->a)) &&
           annotation_eq(a->b, b->b);
}

/* Find struct @p sdecl's method named @p name (methods live in sdecl->b), or
 * NULL. */
const velo_ast_node_t *
method_lookup(const velo_ast_node_t *sdecl, const char *name, uint32_t len)
{
    if (sdecl == NULL || sdecl->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < sdecl->b->items.count; i++) {
        const velo_ast_node_t *m = sdecl->b->items.items[i];
        if (m->text_len == len && memcmp(m->text, name, len) == 0) {
            return m;
        }
    }
    return NULL;
}

/* Whether struct @p sdecl WILL carry the dunder @p name (length @p len) once
 * the front end is done with it — true if the method node already exists
 * (hand-written, or a PRIOR run already synthesized it) or if @p sdecl's own
 * `@derive` mask promises it under @p derive_bit. struct_is_
 * hashable (below) is the ONE predicate hashable_key_ok consults for "does
 * this struct have __eq__/__hash__", and it must give the SAME answer
 * whether it runs from check_struct_fields (BEFORE synthesize_derived_
 * methods has appended the derived method nodes to sdecl->b->items — a
 * `set[P]`/`dict[P, V]` STRUCT FIELD's element type) or from Pass 2's body
 * walk (AFTER synthesis — a local/param/literal's element type), which is
 * why it consults the mask rather than method_lookup alone: a mid-synthesis
 * snapshot would read a `@derive[eq, hash]` struct as unhashable only when
 * asked early, and the two passes would disagree about the same struct. A
 * malformed `@derive` is USUALLY left for its own, real diagnostic elsewhere
 * (synthesize_derived_methods' own velo_lang_meta_derives call, which is
 * given a real sink) — here a failed read just means "no promise", so a
 * dunder already present via method_lookup still counts. Not always, though:
 * asked from check_struct_fields (a struct FIELD's element type), a failed
 * read here still lands on hashable_key_ok's own generic "needs both __eq__
 * and __hash__" message, because that path sets tc->failed before
 * synthesize_derived_methods — guarded by `!tc.failed` — ever runs its own
 * check. Pre-existing (the old method_lookup-only version failed the same
 * struct field the same way, generically), not a regression this predicate
 * introduces; the program is still correctly rejected either way, just with
 * a less specific message for that one path. */
static bool
struct_promises_dunder(const velo_ast_node_t *sdecl, const char *name,
                       uint32_t len, uint32_t derive_bit)
{
    if (method_lookup(sdecl, name, len) != NULL) {
        return true;
    }
    if (sdecl->mono_clone) {
        /* An instantiation's derived methods are real nodes (or were dropped
         * as underivable, prune_underivable_hash): the template's mask
         * promises what this clone may not hold. */
        return false;
    }
    uint32_t mask = 0;
    return velo_lang_meta_derives(sdecl, &mask, NULL) == VELO_SUCCESS &&
           (mask & derive_bit) != 0;
}

/* Whether struct @p sdecl is hashable: WILL have both __eq__ and __hash__
 * (see struct_promises_dunder). The matched-pair rule elsewhere keeps the
 * two consistent when both are present or both are derived; this predicate
 * does not itself enforce that a mix (one hand-written, one derived) is
 * legal — a `@derive` violation is its own diagnostic, raised independently.
 */
static bool
struct_is_hashable(const velo_ast_node_t *sdecl)
{
    return struct_promises_dunder(sdecl, "__eq__", 6,
                                  VELO_LANG_META_DERIVE_EQ) &&
           struct_promises_dunder(sdecl, "__hash__", 8,
                                  VELO_LANG_META_DERIVE_HASH);
}

/* Whether position type @p p may sit in a tuple key: a scalar key
 * (int/str/bytes/bool/enum/char) or a nested tuple of them
 * (docs/composite-keys-design.md). A struct, float or optional position is
 * refused. */
static bool
tuple_key_position_ok(type_t p)
{
    if (p.kind == TY_INT || p.kind == TY_STRING || p.kind == TY_BYTES ||
        p.kind == TY_BOOL || p.kind == TY_ENUM || p.kind == TY_CHAR) {
        return true;
    }
    if (p.kind == TY_TUPLE && p.elems != NULL && p.nelems > 0) {
        for (uint32_t i = 0; i < p.nelems; i++) {
            if (!tuple_key_position_ok(*p.elems[i])) {
                return false;
            }
        }
        return true;
    }
    return false;
}

/* hashable_key_ok's tuple arm: a tuple keys by its positions, each one a key
 * by tuple_key_position_ok; the first refused position is named. */
static bool
tuple_key_ok(tc_t *tc, type_t e, const velo_ast_node_t *at, const char *what)
{
    for (uint32_t i = 0; i < e.nelems; i++) {
        type_t p = *e.elems[i];
        if (!tuple_key_position_ok(p)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "a tuple %s ('%s') must hold only int, str, bytes, bool, "
                    "enum, char or a tuple of them; position %u is %s",
                    what, tn(e), (unsigned)i, tn(p));
            return false;
        }
    }
    return true;
}

/* The ONE hashable-admission rule for a value compared/deduplicated BY VALUE
 * in a keyed container — a SET element or a DICT key (@p what names the role
 * in diagnostics). A hashable scalar (int/str/bool/enum/char) always may, and
 * so does a `str | None` / `bytes | None`; a
 * STRUCT may iff it has BOTH __eq__ and __hash__ (the matched-pair rule
 * already made the two consistent when both are present). A FLOAT is excluded
 * (unhashable). TY_ANY is permissive (a generic body / unresolved value; a
 * bad instantiation is caught when the concrete type lands), and so is a
 * type parameter (`Dict[K, V]` in a generic signature: each clone re-checks
 * the annotation against the concrete K). Every admission
 * point funnels through here so they agree: the four set points (`Set[T]`
 * annotation, set literal, comprehension, `set(list)`) and the three dict-key
 * points (`Dict[K,V]` annotation, dict literal, dict comprehension) — the
 * dict trio was once three inline copies of a NARROWER rule (int/str/bool),
 * the drift this function exists to prevent. */
bool
hashable_key_ok(tc_t *tc, type_t e, const velo_ast_node_t *at, const char *what)
{
    /* bytes keys by VALUE exactly as str keys do (design
     * §4.11): the same runtime object, the same byte hash/eq on both
     * backends (dict.c's key_is_string / codegen's CT_SET_STR, CT_DICT_SI). */
    if (e.kind == TY_INT || e.kind == TY_STRING || e.kind == TY_BYTES ||
        e.kind == TY_BOOL || e.kind == TY_ENUM || e.kind == TY_CHAR ||
        e.kind == TY_ANY || e.kind == TY_VAR) {
        return true;
    }
    /* A `str | None` / `bytes | None` keys by its payload's bytes, None a
     * value of its own (docs/optional-design.md section 3h). */
    if (e.kind == TY_OPTIONAL && e.elem != NULL &&
        (e.elem->kind == TY_STRING || e.elem->kind == TY_BYTES ||
         e.elem->kind == TY_INT || e.elem->kind == TY_BOOL ||
         e.elem->kind == TY_ENUM || e.elem->kind == TY_CHAR)) {
        return true;
    }
    if (e.kind == TY_TUPLE && e.elems != NULL) {
        return tuple_key_ok(tc, e, at, what);
    }
    if (e.kind == TY_STRUCT && e.sdecl != NULL) {
        /* A derived `__hash__` is built per use: an instantiation whose
         * concrete field cannot hash is refused here, naming the field (the
         * template's derived method promises what the clone drops). */
        const velo_ast_node_t *hm = method_lookup(e.sdecl, "__hash__", 8);
        const velo_ast_node_t *th =
            e.sdecl->mono_clone && e.sdecl->mono_from != NULL
                ? method_lookup(e.sdecl->mono_from, "__hash__", 8)
                : NULL;
        /* an instantiation whose method was dropped, or a template's own
         * derived one; a hand-written `__hash__` is the author's contract */
        bool derived_hash = e.sdecl->mono_clone
                                ? (hm == NULL && th != NULL && th->derived)
                                : (hm != NULL && hm->derived);
        type_t bt;
        type_t targs[2];
        const type_t *args = NULL;
        if (!e.sdecl->mono_clone && e.elem != NULL) {
            targs[0] = *e.elem;
            targs[1] = e.key != NULL ? *e.key : *e.elem;
            args = targs;
        }
        const velo_ast_node_t *bf =
            derived_hash ? derive_hash_blocker(tc, e.sdecl, args, &bt) : NULL;
        if (bf != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "a struct %s ('%s') cannot derive __hash__: field "
                    "'%.*s' of type %s is not hashable (int/bool/char/enum/"
                    "str only)",
                    what, tn(e), (int)bf->text_len, bf->text, tn(bt));
            return false;
        }
        if (struct_is_hashable(e.sdecl)) {
            return true;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a struct %s ('%.*s') needs both __eq__ and __hash__ "
                "so it can be compared by value — add @derive[eq, hash]",
                what, (int)e.sdecl->text_len, e.sdecl->text);
        return false;
    }
    if (e.kind == TY_PROTOCOL) {
        /* `==` on a protocol is identity and the set of satisfying structs
         * is open, so no value rule can hash one; say so and name the way
         * out rather than the generic key list. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a protocol value cannot be a %s: '==' on a protocol is "
                "identity; key by an int or str id it exposes, or a struct "
                "with __eq__ and __hash__",
                what);
        return false;
    }
    if (array_fence(tc, e, at, "a set element or dict key")) {
        return false;
    }
    /* tn(), not kind_name(): the latter spells a tuple as `any` */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "a %s must be int, str, bytes, bool, enum, char, a tuple of "
            "them, `T | None` over one of them, or a struct with __eq__ and "
            "__hash__, not %s",
            what, tn(e));
    return false;
}

/* Whether type @p e may be a SET element — hashable_key_ok with the set's
 * role text. */
bool
set_element_ok(tc_t *tc, type_t e, const velo_ast_node_t *at)
{
    return hashable_key_ok(tc, e, at, "set element");
}

/* Whether type @p e may be a CHANNEL element, reporting via tc_fail at @p at if
 * not. A channel element crosses a task boundary, so the question is exactly
 * "can this value be copied out of the sender's ownership?". The answer per
 * type class is the crossing table's E7 column (crossing.c);
 * this function adds the array fence, the TlsConn rule, the per-position
 * tuple recursion and the diagnostics.
 *
 * A scalar, an enum and a char copy by value. A by-reference value (str /
 * list / set / dict / struct / sum / protocol) is deep-copied into a
 * transferable region the receiver adopts, so it crosses too. A channel is
 * SHARED by a counted reference (E7 SHARE), so it outlives a sender that ends.
 * What cannot cross is a SINGLE-OWNER handle (func / file / socket) — its
 * captured environment or fd belongs to one task — or a future, whose cell is
 * owned by the minting task's pool: sending one would hand out a borrow with no
 * lifetime relation to the receiver. This mirrors the VM's lang_value_deepcopy,
 * which rejects exactly FILE/SOCKET/FUNC and (in a result) the conduits.
 *
 * A heterogeneous TUPLE crosses PER POSITION: every position must itself be
 * an admissible element (so `Tuple[int, Socket]` stays out — the socket is
 * single-owner however it is wrapped). RANGE stays out for now (no native
 * copy helper).
 *
 * TY_ANY is permissive (a generic body / unresolved value). Nested
 * non-copyability (a List[Socket], a struct holding a File or a future) is
 * checked HERE since the member column of the crossing table
 * (velo_lang_crossing_member) read through the one reach walk
 * (tc_type_cross_refused), so the VM's envelope refusal is a belt and the
 * native gate's E7 REFUSE decline unreachable. A member's "not carried yet"
 * kind (a range) is carried by the deep copy: only the
 * element ITSELF needs a slot packing.
 *
 * A Chan nested in the element is shared by a counted reference, so an
 * element type that can reach a channel of itself is refused
 * (tc_type_chan_member): no reference cycle can form.
 *
 * The four channel-element admission points (the `Chan[T]` annotation,
 * send(), recv(), and `for msg in ch` — ITER-CHAN) all
 * funnel through chan_elem_boundary_ok so they agree. */
static bool
chan_elem_ok(tc_t *tc, type_t e, const velo_ast_node_t *at)
{
    if (array_fence(tc, e, at, "a channel element")) {
        return false;
    }
    type_t cyc;
    if (tc_type_chan_member(tc, e, &e, &cyc)) {
        /* A channel's slots hold counted references to the channels inside
         * its elements: one that could hold itself would never be freed. */
        char why[256];
        if (cyc.kind != TY_CHAN && tc_reach_gave_up(tc, why, sizeof why)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "%s cannot be a channel element: %s", tn(e), why);
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s cannot be a channel element: a value of it can hold %s, "
                "so a channel could hold itself and never be freed "
                "(docs/channel-lifetime.md)",
                tn(e), tc_a(tn(cyc)));
        return false;
    }
    bool open = false;
    if (tc_type_reaches_tls_conn(tc, e, &open)) {
        tc_reach_fail(tc, TC_REACH_CHAN_ELEM, e, at);
        return false;
    }
    if (open) {
        tc_defer_reach(tc, TC_REACH_CHAN_ELEM, e, e, at);
    }
    /* WHICH classes cross is the crossing table's E7 column
     * (crossing.c) — the cells the VM's envelope set
     * (velo_lang_chan_elem_is_byref) and the native gate's E7 cells read
     * too. A by-value scalar and an unresolved `any` SHARE the slot; str /
     * bytes (the STRING row cell for cell), List / Set /
     * Dict, struct, sum, protocol, tuple and a bare pure function value COPY;
     * everything else REFUSES.
     * What stays here is the checker's own recursion: a tuple crosses PER
     * POSITION. */
    velo_lang_cross_row_t xcls = tc_cross_row_of(e);
    if (velo_lang_crossing(VELO_LANG_CROSS_CHAN_ELEM, xcls).mode !=
        VELO_LANG_CROSS_MODE_REFUSE) {
        bool func_open = false;
        if (xcls == VELO_LANG_CROSS_ROW_FUNC && e.kind == TY_FUNC &&
            e.sig != NULL && e.sig->effects != 0) {
            /* only a pure function value is carried on a channel (a parking
             * or mutating one crosses a spawn, not yet a send) */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "%s cannot be a channel element: only a pure function "
                    "value is carried on a channel (a parking or mutating "
                    "one is not yet)",
                    tn(e));
            return false;
        }
        if ((xcls != VELO_LANG_CROSS_ROW_FUNC || e.kind != TY_FUNC) &&
            tc_type_reaches_func(tc, e, &func_open)) {
            /* The E7 FUNC cell COPIES a bare pure function value only, and
             * a function value NESTED in the element -- a struct field, a List
             * / Dict element, AN IMPLEMENTOR'S field -- would otherwise ride
             * the element's own COPY cell past it. Kept beside the member walk
             * below because this walk DOES enumerate a protocol's implementors
             * (the member walk does not: its open-set argument is about Chan
             * members). */
            tc_reach_fail(tc, TC_REACH_CHAN_FUNC, e, at);
            return false;
        }
        if (func_open) {
            tc_defer_reach(tc, TC_REACH_CHAN_FUNC, e, e, at);
        }
        type_t hit;
        if (xcls != VELO_LANG_CROSS_ROW_TUPLE && e.kind != TY_FUNC &&
            tc_type_cross_refused(tc, e, VELO_LANG_CROSS_CHAN_ELEM, &hit, at)) {
            /* A MEMBER whose E7 member cell REFUSES: a File,
             * Socket or future nested in the element -- a struct
             * field, a List / Dict element, a sum variant's field -- rides
             * no deep copy (the VM's envelope refused it at
             * run time, "cannot send this value on a channel"). One walk,
             * at ANY depth; a protocol's implementors are not enumerated
             * (typecheck_annot_reach.c tls_reach), so a File / Chan member
             * behind one stays the VM's run-time refusal. */
            tc_cross_fail(tc, VELO_LANG_CROSS_CHAN_ELEM, e, hit, at);
            return false;
        }
        if (xcls != VELO_LANG_CROSS_ROW_TUPLE) {
            return true;
        }
        /* Per position — the tuple itself is copyable (the VM's tagged-list
         * deep copy is already per-position; the C backend re-mints str
         * positions), but a single-owner handle does not become crossable
         * by riding inside one. */
        if (e.elems != NULL && e.nelems > 0) {
            for (uint32_t i = 0; i < e.nelems; i++) {
                if (e.elems[i] == NULL || !chan_elem_ok(tc, *e.elems[i], at)) {
                    return false; /* the position's own tc_fail reported */
                }
            }
            return true;
        }
        /* A degraded tuple (no vector) falls through — believed unreachable
         * (Tuple[] is a parse error, bare `tuple` has its own diagnostic, a
         * generic's Chan[T] reports T), kept as the safe refusal. */
    }
    /* Two reasons a type lands here, and the message must not conflate them: a
     * handle or conduit CANNOT cross (it is single-owner), while a range
     * perfectly well could and is simply not carried yet (no native copy
     * helper). Saying "cannot cross a task boundary … not range" would be
     * plainly untrue.
     *
     * tn(), not kind_name(): the latter's default arm answers "any", so a
     * Chan[Chan[int]] / Chan[Future[int]] / tuple / range / enum element would
     * all read "…not any" — nonsense beside a message listing `any` as
     * acceptable. The other channel diagnostics use tn() too. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "%s is not supported as a channel element (int, float, bool, "
            "char, an enum, str, bytes, list, set, dict, a struct, a sum, a "
            "protocol, a tuple of these, or a channel are)",
            tn(e));
    return false;
}

/* chan_elem_ok, never nested (tc_t's chan_elem_checking). */
bool
chan_elem_boundary_ok(tc_t *tc, type_t e, const velo_ast_node_t *at)
{
    if (tc->chan_elem_checking) {
        return true; /* a `Chan[X]` field met by a walk: checked where it is
                      * declared */
    }
    tc->chan_elem_checking = true;
    bool ok = chan_elem_ok(tc, e, at);
    tc->chan_elem_checking = false;
    return ok;
}

/* ---- a generic struct instance's channels (tc_refuse_struct_chan_binding) */

/* The distinct instances one walk enters: a cycle (`S[T]: n: List[S[T]]`)
 * and a diamond of instances are each walked once. A walk that would enter
 * more stops there: a deeper instance is checked at its own constructor or
 * annotation, which any value of it needs. */
#define CHAN_INST_MAX 32

typedef struct {
    const velo_ast_node_t *at;
    type_t inst; /* the instance whose field is being walked */
    const velo_ast_node_t *field;
    type_t seen[CHAN_INST_MAX];
    int nseen;
} chan_inst_walk_t;

static bool chan_inst_fields_ok(tc_t *tc, chan_inst_walk_t *w, type_t inst);

/* Walk field type @p ft as declared (its type variables free) under the
 * bindings @p b: every channel whose element names a variable is checked at
 * its substituted element, and a generic struct reached with a variable
 * argument is entered at its substituted instance. A var-free position was
 * checked where it is spelled, so it is not walked again. */
static bool
chan_inst_type_ok(tc_t *tc, chan_inst_walk_t *w, type_t ft,
                  const tvar_binding_t *b, int nb)
{
    if (!type_has_var(&ft)) {
        return true;
    }
    switch (ft.kind) {
    case TY_CHAN: {
        const type_t *parts[2] = {ft.elem, ft.key};
        for (int i = 0; i < 2; i++) {
            if (parts[i] == NULL || !type_has_var(parts[i])) {
                continue;
            }
            type_t e = subst(tc, *parts[i], b, nb);
            if (!chan_elem_boundary_ok(tc, e, w->at)) {
                tc_fail_context(
                    tc, "%s field '%.*s' holds a Chan[%s]: ", tn(w->inst),
                    (int)w->field->text_len, w->field->text, tn(e));
                return false;
            }
            if (!chan_inst_type_ok(tc, w, *parts[i], b, nb)) {
                return false;
            }
        }
        return true;
    }
    case TY_TUPLE:
        for (uint32_t i = 0; ft.elems != NULL && i < ft.nelems; i++) {
            if (ft.elems[i] != NULL &&
                !chan_inst_type_ok(tc, w, *ft.elems[i], b, nb)) {
                return false;
            }
        }
        break;
    case TY_FUNC:
        for (int i = 0; ft.sig != NULL && i < ft.sig->nparams; i++) {
            if (!chan_inst_type_ok(tc, w, ft.sig->params[i], b, nb)) {
                return false;
            }
        }
        return ft.sig == NULL || chan_inst_type_ok(tc, w, ft.sig->ret, b, nb);
    case TY_STRUCT: {
        if (ft.sdecl == NULL || ft.sdecl->c == NULL) {
            return true;
        }
        /* The walk's instance and field are restored after the nested
         * instance: a refusal names the innermost field that holds it. */
        type_t saved_inst = w->inst;
        const velo_ast_node_t *saved_field = w->field;
        bool ok = chan_inst_fields_ok(tc, w, subst(tc, ft, b, nb));
        w->inst = saved_inst;
        w->field = saved_field;
        return ok;
    }
    default:
        break;
    }
    if (ft.key != NULL && !chan_inst_type_ok(tc, w, *ft.key, b, nb)) {
        return false;
    }
    return ft.elem == NULL || chan_inst_type_ok(tc, w, *ft.elem, b, nb);
}

/* Every field of generic struct instance @p inst (var-free arguments), once
 * per distinct instance in the walk. */
static bool
chan_inst_fields_ok(tc_t *tc, chan_inst_walk_t *w, type_t inst)
{
    const velo_ast_node_t *d = inst.sdecl;
    if (d == NULL || d->kind != VELO_AST_STRUCT_DECL || d->c == NULL) {
        return true;
    }
    for (int i = 0; i < w->nseen; i++) {
        if (inst_type_same(&w->seen[i], &inst)) {
            return true;
        }
    }
    if (w->nseen >= CHAN_INST_MAX) {
        return true;
    }
    w->seen[w->nseen++] = inst;
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, w->at, "out of memory");
        return false;
    }
    int nb = struct_instance_bindings(&inst, b);
    bool ok = true;
    for (size_t i = 0; i < d->items.count && ok; i++) {
        const velo_ast_node_t *f = d->items.items[i];
        if (f == NULL || f->kind != VELO_AST_FIELD) {
            continue;
        }
        const velo_ast_node_t *saved = tc->tparam_scope;
        tc->tparam_scope = d->c;
        type_t ft = tc_field_type(tc, f);
        tc->tparam_scope = saved;
        w->inst = inst;
        w->field = f;
        ok = chan_inst_type_ok(tc, w, ft, b, nb);
    }
    tc_bindings_pop(tc);
    return ok;
}

bool
tc_refuse_struct_chan_binding(tc_t *tc, const velo_ast_node_t *at,
                              const velo_ast_node_t *sdecl, const type_t *tuple,
                              int nt, bool *walked)
{
    *walked = false;
    /* After an error the context prefix would land on another message; in
     * a walk, the instance is one a field annotation forms, checked where
     * that annotation is declared (outside any walk). */
    if (tc->failed || tc->chan_elem_checking || tc->chan_inst_checking) {
        return false;
    }
    type_t inst = struct_type(sdecl);
    inst.elem = nt >= 1 ? elem_ptr(tc, tuple[0]) : NULL;
    inst.key = nt >= 2 ? elem_ptr(tc, tuple[1]) : NULL;
    /* On the heap: the seen set is too big for the checker's frame budget. */
    chan_inst_walk_t *w = calloc(1, sizeof *w);
    if (w == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return true;
    }
    w->at = at;
    w->inst = inst;
    tc->chan_inst_checking = true;
    bool ok = chan_inst_fields_ok(tc, w, inst);
    tc->chan_inst_checking = false;
    free(w);
    *walked = ok;
    return !ok;
}

/* `__name__`: a protocol slot of the language, never a private name. */
static bool
name_is_dunder(const char *name, uint32_t len)
{
    return len >= 5 && name[0] == '_' && name[1] == '_' &&
           name[len - 1] == '_' && name[len - 2] == '_';
}

/* Does method @p m provide protocol slot @p sig: the same arity, return and
 * parameter annotations and -- unless @p any_receiver -- the same receiver
 * spelling (`mut self` vs `self`, see struct_satisfies_protocol)? */
static bool
slot_provided(const velo_ast_node_t *m, const velo_ast_node_t *sig,
              bool any_receiver)
{
    if (m == NULL || m->items.count != sig->items.count ||
        !annotation_eq(m->a, sig->a)) {
        return false;
    }
    if (!any_receiver && m->items.count > 0 &&
        m->items.items[0]->flag != sig->items.items[0]->flag) {
        return false; /* `mut self` vs `self`: see the doc above */
    }
    for (size_t p = 0; p < sig->items.count; p++) {
        if (!annotation_eq(m->items.items[p]->a, sig->items.items[p]->a)) {
            return false;
        }
        /* A `mut` parameter is part of the slot's signature like `mut self`:
         * a caller through the protocol checks door D3 against the slot's
         * spelling. */
        if (p > 0 && m->items.items[p]->flag != sig->items.items[p]->flag) {
            return false;
        }
    }
    return true;
}

/* Structural satisfaction: does struct @p sdecl provide a method matching every
 * one of protocol @p proto's signatures (same name, arity, receiver
 * mutability, and parameter/return type annotations)?
 *
 * RECEIVER MUTABILITY IS PART OF THE DECLARED SIGNATURE: a
 * `mut self` method satisfies only a `mut self` slot and a `self` method
 * only a `self` slot, so a protocol's satisfiers are exactly the structs
 * that spelled its receiver — `http.Resource` (`mut self`) and
 * `http.Handler` (`self`) are disjoint, which is what "the one line of
 * difference is `mut self`" (Resource's doc) needs to be literally true.
 * Letting a `mut self` method stand in for a `self` slot made every
 * `Resource` a `Handler` by accident (same name, same types): a stateful
 * struct silently served stateless, and the C backend's receiver proof —
 * which must refuse a `mut self` satisfier in a snapshot receiver's
 * fan-out — declining the whole dispatch for a satisfier the program never
 * meant. The other direction is refused too, kept symmetric. This is a
 * rule about the DECLARED signature, not a guarantee that a `self` method
 * never mutates: a `self` body may still append to a container field or
 * call a `mut self` helper through `self` (pre-existing, unchanged here);
 * what a hidden child may actually do to a receiver is the C backend's
 * receiver proof's question (param_is_read_only_rec), not this one's.
 * codegen_struct.c's struct_provides_slot mirrors this — the dispatch switch
 * and this predicate must name the same structs. */
bool
struct_satisfies_protocol(const velo_ast_node_t *sdecl,
                          const velo_ast_node_t *proto)
{
    if (sdecl == NULL || proto == NULL || proto->b == NULL) {
        return false;
    }
    for (size_t i = 0; i < proto->b->items.count; i++) {
        const velo_ast_node_t *sig = proto->b->items.items[i];
        /* A `_` slot is private to its protocol's module: a struct of
         * another module cannot satisfy it, or a protocol declared by the
         * caller would reach that struct's private method through its own
         * slot of the same name. */
        if (velo_ast_name_is_private(sig->text, sig->text_len) &&
            !name_is_dunder(sig->text, sig->text_len) &&
            sdecl->mod_id != proto->mod_id) {
            return false;
        }
        if (!slot_provided(method_lookup(sdecl, sig->text, sig->text_len), sig,
                           false)) {
            return false;
        }
    }
    return true;
}

/* A row struct_satisfies_protocol accepts for @p pd. */
static bool
row_satisfies(const tc_t *tc, int i, const velo_ast_node_t *pd)
{
    const velo_ast_node_t *sd = tc->structs[i];
    return sd != NULL && sd->kind == VELO_AST_STRUCT_DECL &&
           struct_satisfies_protocol(sd, pd);
}

/* Index the methods of every row of tc->structs not yet indexed, by name
 * (tc->method_idx); a rollback below the indexed rows rebuilds it. False on
 * out of memory. */
static bool
method_idx_sync(tc_t *tc)
{
    if (tc->method_seen > tc->nstructs) {
        tc_nameidx_free(&tc->method_idx);
        free(tc->method_row);
        tc->method_row = NULL;
        tc->method_row_cap = 0;
        tc->method_seen = 0;
    }
    for (; tc->method_seen < tc->nstructs; tc->method_seen++) {
        const velo_ast_node_t *sd = tc->structs[tc->method_seen];
        if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || sd->b == NULL) {
            continue;
        }
        for (size_t i = 0; i < sd->b->items.count; i++) {
            const velo_ast_node_t *m = sd->b->items.items[i];
            int e = tc->method_idx.n;
            if (e == tc->method_row_cap) {
                int cap = e == 0 ? 64 : e * 2;
                int *g = realloc(tc->method_row, (size_t)cap * sizeof *g);
                if (g == NULL) {
                    return false;
                }
                tc->method_row = g;
                tc->method_row_cap = cap;
            }
            if (!tc_nameidx_add(&tc->method_idx, m->text != NULL ? m->text : "",
                                m->text != NULL ? m->text_len : 0)) {
                return false;
            }
            tc->method_row[e] = tc->method_seen;
        }
    }
    return true;
}

/* Test the rows of tc->structs that @p s has not seen and append the ones
 * that satisfy its protocol, ascending. A satisfier has a method named like
 * the protocol's first slot, so only those rows are tested (every row, for a
 * protocol without slots). False on out of memory, @p s as it was. */
static bool
satisfiers_sync(tc_t *tc, tc_satisfiers_t *s)
{
    const velo_ast_node_t *pd = s->proto;
    const int from = s->seen;
    const int n0 = s->n;
    int *cand = NULL;
    int ncand = 0;
    int cand_cap = 0;
    if (pd->b != NULL && pd->b->items.count > 0) {
        if (!method_idx_sync(tc)) {
            return false;
        }
        const velo_ast_node_t *slot = pd->b->items.items[0];
        /* Newest first (rows non-increasing), so the rows below `from` end
         * the walk and a duplicate row is the one just taken. */
        for (int e = tc_nameidx_next(&tc->method_idx, -1, slot->text,
                                     slot->text_len);
             e >= 0 && tc->method_row != NULL && tc->method_row[e] >= from;
             e = tc_nameidx_next(&tc->method_idx, e, slot->text,
                                 slot->text_len)) {
            int row = tc->method_row[e];
            if (row >= tc->nstructs || (ncand > 0 && cand[ncand - 1] == row)) {
                continue;
            }
            if (ncand == cand_cap) {
                cand_cap = cand_cap == 0 ? 16 : cand_cap * 2;
                int *g = realloc(cand, (size_t)cand_cap * sizeof *g);
                if (g == NULL) {
                    free(cand);
                    return false;
                }
                cand = g;
            }
            cand[ncand++] = row;
        }
        for (int a = 0, b = ncand - 1; a < b; a++, b--) {
            int t = cand[a];
            cand[a] = cand[b];
            cand[b] = t;
        }
    } else if (pd->b != NULL) {
        cand = malloc((size_t)(tc->nstructs - from + 1) * sizeof *cand);
        if (cand == NULL) {
            return false;
        }
        for (int i = from; i < tc->nstructs; i++) {
            cand[ncand++] = i;
        }
    }
    for (int c = 0; c < ncand; c++) {
        if (!row_satisfies(tc, cand[c], pd)) {
            continue;
        }
        if (s->n >= s->cap) {
            int cap = s->cap == 0 ? 8 : s->cap * 2;
            int *g = realloc(s->rows, (size_t)cap * sizeof *g);
            if (g == NULL) {
                free(cand);
                s->n = n0;
                return false;
            }
            s->rows = g;
            s->cap = cap;
        }
        assert(s->n >= 0 && s->n < s->cap);
        s->rows[s->n++] = cand[c];
    }
    free(cand);
    s->seen = tc->nstructs;
    return true;
}

/* @ref tc_protocol_satisfiers (typecheck_seam_types.h). */
const tc_satisfiers_t *
tc_protocol_satisfiers(tc_t *tc, const velo_ast_node_t *pd)
{
    if (!tc->satisfiers_live) {
        return NULL;
    }
    int k = tc_ptrmap_get(&tc->satisfiers_by_proto, pd);
    if (k < 0) {
        if (tc->nsatisfiers == tc->satisfiers_cap) {
            int cap = tc->satisfiers_cap == 0 ? 16 : tc->satisfiers_cap * 2;
            tc_satisfiers_t **g = (tc_satisfiers_t **)realloc(
                (void *)tc->satisfiers, (size_t)cap * sizeof *g);
            if (g == NULL) {
                return NULL;
            }
            tc->satisfiers = g;
            tc->satisfiers_cap = cap;
        }
        tc_satisfiers_t *fresh = calloc(1, sizeof *fresh);
        k = tc->nsatisfiers;
        if (fresh == NULL || !tc_ptrmap_put(&tc->satisfiers_by_proto, pd, k)) {
            free(fresh);
            return NULL;
        }
        fresh->proto = pd;
        tc->satisfiers[tc->nsatisfiers++] = fresh;
    }
    tc_satisfiers_t *s = tc->satisfiers[k];
    /* Defensive: the one rollback (an out-of-memory io struct) undoes the
     * append it just made, with no ask in between. */
    while (s->n > 0 && s->rows[s->n - 1] >= tc->nstructs) {
        s->n--;
    }
    if (s->seen > tc->nstructs) {
        s->seen = tc->nstructs;
    }
    if (s->seen < tc->nstructs && !satisfiers_sync(tc, s)) {
        return NULL;
    }
#ifndef NDEBUG
    /* DEBUG CROSS-CHECK on small tables: every row still answers as it did,
     * so no struct's methods changed under the list. */
    if (tc->nstructs <= 256) {
        int j = 0;
        for (int i = 0; i < tc->nstructs; i++) {
            if (row_satisfies(tc, i, pd)) {
                assert(j < s->n && s->rows[j] == i);
                j++;
            }
        }
        assert(j == s->n);
    }
#endif
    return s;
}

/* @ref tc_protocol_satisfiers_free (typecheck_seam_types.h). */
void
tc_protocol_satisfiers_free(tc_t *tc)
{
    for (int i = 0; i < tc->nsatisfiers; i++) {
        free(tc->satisfiers[i]->rows);
        free(tc->satisfiers[i]);
    }
    free((void *)tc->satisfiers);
    tc->satisfiers = NULL;
    tc->nsatisfiers = 0;
    tc->satisfiers_cap = 0;
    tc_ptrmap_free(&tc->satisfiers_by_proto);
    tc_nameidx_free(&tc->method_idx);
    free(tc->method_row);
    tc->method_row = NULL;
    tc->method_row_cap = 0;
    tc->method_seen = 0;
}

/* @ref sum_satisfies_protocol (typecheck_internal.h). */
bool
sum_satisfies_protocol(const velo_ast_node_t *sum, const velo_ast_node_t *proto)
{
    if (sum == NULL || sum->kind != VELO_AST_SUM_DECL ||
        sum->items.count == 0) {
        return false;
    }
    for (size_t i = 0; i < sum->items.count; i++) {
        const velo_ast_node_t *v = sum->items.items[i]->named_decl;
        if (v == NULL || !struct_satisfies_protocol(v, proto)) {
            return false;
        }
    }
    return true;
}

const char *
protocol_receiver_hint(type_t from, type_t to, char *buf, size_t cap)
{
    buf[0] = '\0';
    /* A plain value in a `shared` slot: a distinct type, copied explicitly. */
    if (from.kind == TY_DICT &&
        (to.kind == TY_SHARED_DICT || to.kind == TY_SERVED_DICT)) {
        snprintf(buf, cap, "; copy one in with `%s(d)`", tn(to));
        return buf;
    }
    if (from.kind == TY_SET && to.kind == TY_SHARED_SET) {
        snprintf(buf, cap, "; a shared Set is not copied from a Set yet");
        return buf;
    }
    if (from.kind == TY_LIST && to.kind == TY_SHARED_LIST) {
        snprintf(buf, cap, "; copy one in with `%s(xs)`", tn(to));
        return buf;
    }
    if (from.kind != TY_STRUCT || to.kind != TY_PROTOCOL ||
        from.sdecl == NULL || to.sdecl == NULL || to.sdecl->b == NULL) {
        return buf;
    }
    /* Only when the receiver spelling is the SOLE obstacle: every slot is
     * provided once receivers are ignored. */
    for (size_t i = 0; i < to.sdecl->b->items.count; i++) {
        const velo_ast_node_t *sig = to.sdecl->b->items.items[i];
        if (!slot_provided(method_lookup(from.sdecl, sig->text, sig->text_len),
                           sig, true)) {
            return buf;
        }
    }
    for (size_t i = 0; i < to.sdecl->b->items.count; i++) {
        const velo_ast_node_t *sig = to.sdecl->b->items.items[i];
        const velo_ast_node_t *m =
            method_lookup(from.sdecl, sig->text, sig->text_len);
        if (!slot_provided(m, sig, false)) {
            bool mut_m = m->items.items[0]->flag;
            /* Short on purpose: the diagnostic buffer is
             * VELO_LANG_EVAL_ERROR_MAX (160) bytes and the hint follows a
             * sentence that already names both types. */
            snprintf(buf, cap, "; '%.*s.%.*s' declares `%s`, the slot `%s`",
                     (int)from.sdecl->text_len, from.sdecl->text,
                     (int)m->text_len, m->text, mut_m ? "mut self" : "self",
                     mut_m ? "self" : "mut self");
            return buf;
        }
    }
    return buf;
}

/* bool counts as a number (Python's bool-is-int): usable in arithmetic,
 * bitwise, and comparison. (`and`/`or`/`not` and if/while conditions accept any
 * value via truthiness — this predicate is only about numeric contexts.) */
bool
is_number(type_t t)
{
    /* A generic type parameter is treated like `any` in a body (its concrete
     * type is only known at instantiation), so numeric ops on it are allowed.
     */
    return t.kind == TY_INT || t.kind == TY_FLOAT || t.kind == TY_BOOL ||
           t.kind == TY_ANY || t.kind == TY_VAR;
}

/* An integer-like type for result typing: int or bool (which is 0/1). */
bool
is_int_like(ty_kind_t k)
{
    return k == TY_INT || k == TY_BOOL || k == TY_ANY;
}

/* The least upper bound of two element kinds for list-literal inference: equal
 * kinds stay, int/float widen to float, anything else gives up to "any". */
static ty_kind_t
join_kind(ty_kind_t a, ty_kind_t b)
{
    if (a == b) {
        return a;
    }
    if ((a == TY_INT && b == TY_FLOAT) || (a == TY_FLOAT && b == TY_INT)) {
        return TY_FLOAT;
    }
    return TY_ANY;
}

/* Join two element/key pointers (a container join's per-position step).
 * Returns false when BOTH sides are typed and share no common type — the
 * container join is then itself unjoinable (`[None] if c else [1]`
 * would join to an element-less List, which no backend can render or lower;
 * the VM would print `[<value>]`). A NULL (untyped) side is an EMPTY literal's
 * "no element yet" and is the identity, exactly as TY_ANY is at the top of
 * type_join: `[] if c else [1]` is a List[int].
 * *out is NULL only when both sides are NULL.
 *
 * A NESTED position is INVARIANT: int and float do not widen here. The top-
 * level widening is sound only because the arm/element is converted where it
 * is joined (mark_widen's I2F); nothing converts the elements of an already-
 * built List[int], so `[[1], [2.5]]` joining to List[List[float]] read the
 * int 1 back as the denormal 5e-324 on both backends. Two different kinds
 * here are therefore unjoinable, like any other conflict. */
static bool
join_ptr(tc_t *tc, const type_t *a, const type_t *b, const type_t **out)
{
    if (a == NULL || b == NULL) {
        *out = a == NULL ? b : a;
        return true;
    }
    if (a->kind != b->kind && a->kind != TY_ANY && b->kind != TY_ANY) {
        *out = NULL;
        return false; /* no widening under a container: see above */
    }
    type_t j = type_join(tc, *a, *b);
    if (j.kind == TY_ANY) {
        *out = NULL;
        return false;
    }
    *out = intern(tc, j);
    return true;
}

/* Two struct (or channel, or error-union) types join only when they are one
 * type: the same decl and invariantly equal arguments (`[G("b"), G(3)]` has no
 * element type; nor has `[fi(), fs()]` over `int ! E` and `str ! E`). An
 * untyped argument is the identity, so the typed side's argument wins. */
static type_t
join_struct_args(type_t a, type_t b)
{
    if (!assignable(a, b)) { /* nominal + invariant arguments, symmetric */
        return scalar(TY_ANY);
    }
    if (a.elem == NULL) {
        a.elem = b.elem;
    }
    if (a.key == NULL) {
        a.key = b.key;
    }
    return a;
}

/* The least upper bound of two types, for inferring a literal's element type:
 * equal container kinds join element-wise; int/float widen to float; a struct/
 * enum joins with itself; anything else gives up to "any". */
type_t
type_join(tc_t *tc, type_t a, type_t b)
{
    if (a.kind == TY_ANY) {
        return b;
    }
    if (b.kind == TY_ANY) {
        return a;
    }
    /* A JOIN IS A LEAST UPPER BOUND, so two different refinements — or a
     * refinement and its own base — join to the BASE.
     *
     * Without this the scalar arm's `default: return a;` hands back WHICHEVER
     * SIDE CAME FIRST, and a mixed container literal became a way in with the
     * outcome depending on element order. MEASURED: with `p: Pos`,
     * `xs: List[Pos] = [p, -5]` was ACCEPTED and `xs[1]` then read `-5` back
     * out as a Pos, while `[-5, p]` was correctly refused. type_invariant_eq
     * closed the COMPARE; this closes the INFERENCE that feeds it, and the two
     * are separate doors into the same room. */
    if (a.refine != b.refine) {
        a.refine = NULL;
        b.refine = NULL;
    }
    if (a.kind == b.kind) {
        switch (a.kind) {
        case TY_LIST: {
            const type_t *e = NULL;
            return join_ptr(tc, a.elem, b.elem, &e) ? list_of(e)
                                                    : scalar(TY_ANY);
        }
        case TY_TUPLE: {
            /* Fixed arity: only same-arity tuples join, per position. A
             * mismatch (or a degraded untyped side) gives up to any, like any
             * other unjoinable pair. */
            if (a.elems == NULL || b.elems == NULL || a.nelems != b.nelems) {
                return scalar(TY_ANY);
            }
            const type_t *joined[TC_MAX_PARAMS];
            if (a.nelems > TC_MAX_PARAMS) {
                return scalar(TY_ANY);
            }
            for (uint32_t i = 0; i < a.nelems; i++) {
                if (!join_ptr(tc, a.elems[i], b.elems[i], &joined[i]) ||
                    joined[i] == NULL) {
                    return scalar(TY_ANY); /* positions don't join */
                }
            }
            return tuple_of_n(tc, joined, a.nelems);
        }
        case TY_SET: {
            const type_t *e = NULL;
            return join_ptr(tc, a.elem, b.elem, &e) ? set_of(e)
                                                    : scalar(TY_ANY);
        }
        case TY_DICT: {
            const type_t *k = NULL;
            const type_t *v = NULL;
            if (!join_ptr(tc, a.key, b.key, &k) ||
                !join_ptr(tc, a.elem, b.elem, &v)) {
                return scalar(TY_ANY); /* unjoinable keys or values */
            }
            return dict_of(k, v);
        }
        case TY_STRUCT:
        case TY_CHAN:
        case TY_ERRUNION:
        case TY_SHARED_DICT: /* invariant arguments, as a Chan's */
        case TY_SHARED_SET:
        case TY_SHARED_LIST:
        case TY_SERVED_DICT:
            return join_struct_args(a, b);
        case TY_ENUM:
        case TY_PROTOCOL:
        case TY_SUM:
            return a.sdecl == b.sdecl ? a : scalar(TY_ANY);
        case TY_FUTURE:
            a.contained = a.contained && b.contained;
            return a;
        case TY_FUNC:
            if (a.sig != NULL && b.sig != NULL &&
                !fn_sig_positions_eq(a.sig, b.sig)) {
                return scalar(TY_ANY); /* `(int) -> int` vs `(str) -> int` */
            }
            /* two function values that disagree on a `mut`
             * position join to the type that has the `mut` (`grow if c else
             * show` may mutate its argument); the positions' own types are
             * the first side's, as before (assignable judges each arm). The
             * EFFECT SETS join to their union (`fast if c else slow` may
             * park). */
            if (a.sig != NULL && b.sig != NULL &&
                ((b.sig->mut_params & ~a.sig->mut_params) != 0 ||
                 (b.sig->effects & ~a.sig->effects) != 0)) {
                tc_sig_t *fs = tc_sig_push(tc);
                if (fs == NULL) {
                    return a;
                }
                *fs = *a.sig;
                fs->mut_params |= b.sig->mut_params;
                fs->effects |= b.sig->effects;
                const struct sig_s *interned = intern_sig(tc, fs);
                tc_sig_pop(tc);
                if (interned != NULL) {
                    a.sig = interned;
                }
            }
            return a;
        default:
            return a; /* same scalar kind */
        }
    }
    return scalar(join_kind(a.kind, b.kind)); /* numeric widening, else any */
}

/* Fold one element type into a literal's running element type. The FIRST
 * element seeds it; thereafter it is type_join, EXCEPT that once the running
 * type is TY_ANY — join_kind's "no common type" verdict on a conflict — it
 * stays TY_ANY.
 *
 * This is the STICKY guard the literal folds need and type_join alone cannot
 * give them: type_join treats a TY_ANY operand as the absorbing "unknown"
 * identity (an empty literal, a return accumulator), so `type_join(any, e)`
 * hands back `e` — which for a fold means a THIRD element ERASES a conflict the
 * first two already proved. `[1, [2], [3]]` folded join(int,list)=any at
 * element 2, then element 3 absorbed the any back to List[int], so
 * reject_any_literal never fired and the scalar 1 was later read as a container
 * pointer (SEGFAULT, both backends). Keeping the conflict sticky lets
 * reject_any_literal see it. Mirrors the ret_acc accumulator's own sticky guard
 * (see the VELO_AST_RETURN case in check_stmt). Callers: check_seq_literal,
 * check_dict_literal (key and value), and the VELO_AST_SET fold. */
type_t
join_literal_elem(tc_t *tc, type_t acc, type_t e, bool first)
{
    if (first) {
        return e;
    }
    if (acc.kind == TY_ANY) {
        return acc; /* a conflict, once proven, cannot be un-seen */
    }
    return type_join(tc, acc, e);
}
