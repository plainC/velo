/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Container slots and value rendering: container element ctypes, slot
 * stores and reads, the slot casts, the print gate (render_type_ok) and
 * lower_native_print_stmt (whose line renders through velo/lang/render.h's
 * shared walker and the unit's descriptors, codegen_render_desc.c), channel
 * payload encode / decode, and the cx delegate trampolines for names and zeros.
 * Split out of codegen.c; see that file's header for the family. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h" /* chan_payload_is_counted */
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* the joint every minted name is built on */
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/types.h"

/* The C type stored in a container's (list element / dict value) int64 slot,
 * from the CONTAINER node's static type. NULL rtype/elem -> CT_OTHER. */
cg_ctype_t
container_elem_ctype(const velo_ast_node_t *container)
{
    if (container == NULL || container->rtype == NULL) {
        return CT_OTHER;
    }
    return ctype_of_type(tsubst_resolve(container->rtype->elem));
}

/* @ref container_elem_takes_none (codegen_expr_internal.h). */
bool
container_elem_takes_none(const velo_ast_node_t *container)
{
    const struct velo_lang_type *e =
        container != NULL && container->rtype != NULL
            ? tsubst_resolve(container->rtype->elem)
            : NULL;
    return ct_slot_takes_none(container_elem_ctype(container)) ||
           (e != NULL && e->nullable);
}

/* CX_DELEGATE trampoline: a C type spelling (ast = the struct decl, type =
 * the resolved type, ct = the emission category). */
void
cx_emit_native_type(cg_t *cg, const cx_node_t *self)
{
    emit_native_type(cg, self->mod, (cg_ctype_t)self->ct, self->ast,
                     self->type);
}

/* cx writer: the bare velo_cgtup_* shape name (no trailing separator) — for
 * call positions like `velo_cgtup_X___I___eq(`, where emit_native_type's
 * trailing space would split the identifier. */
void
cx_emit_tup_cname(cg_t *cg, const cx_node_t *self)
{
    emit_tup_cname(cg, self->type);
}

void
cx_emit_eu_cname(cg_t *cg, const cx_node_t *self)
{
    emit_eu_cname(cg, self->type);
}

/* Fold @p idx (an INT literal, optionally under one unary minus — the same
 * shape the checker's const_int_index folds and bounds-checked) into a tuple
 * POSITION for @p tt. The checker proved the bounds; this re-fold exists
 * because codegen is self-sufficient by contract (it re-checks, it does not
 * trust). The value comes from THE constant fold (velo_ast_fold_int, gitea
 * no INT64_MIN negation in the compiler). False = not a constant
 * (the gate declines it first). */
bool
tuple_const_pos(const struct velo_lang_type *tt, const velo_ast_node_t *idx,
                uint32_t *out)
{
    if (idx == NULL) {
        return false;
    }
    const velo_ast_node_t *lit =
        idx->kind == VELO_AST_UNARY && idx->op == VELO_TOK_MINUS ? idx->a : idx;
    int64_t v = 0;
    if (lit == NULL || lit->kind != VELO_AST_INT ||
        velo_ast_fold_int(idx, NULL, &v) != VELO_AST_FOLD_OK) {
        return false;
    }
    tt = tsubst_resolve(tt);
    if (tt == NULL || tt->kind != VELO_LT_TUPLE || tt->nelems == 0) {
        return false;
    }
    if (v < 0) {
        v += (int64_t)tt->nelems;
    }
    if (v < 0 || v >= (int64_t)tt->nelems) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

/* A value stored into a `T | None` container slot (DEC-OPT-4 (c)): a None
 * is the 0 slot; an optional or a T (wrapped, the family named from the
 * value's own type) goes through `velo_cgopt_<t>___I___cell`, which mints
 * a present record and returns 0 for an absent one. */
static cx_node_t *
lower_optional_slot_store(cg_t *cg, uint16_t mod, const velo_ast_node_t *val)
{
    if (val->kind == VELO_AST_NONE) {
        return cx_text(cg, "(int64_t)0");
    }
    if (val->rtype != NULL && val->rtype->kind == VELO_LT_NONE) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_native_expr(cg, mod, val));
        cx_push(cg, seq, cx_text(cg, ", (int64_t)0)"));
        return seq;
    }
    char name[192];
    char tok[160];
    bool named;
    if (ctype_of(val) == CT_OPTIONAL) {
        named = opt_cname_buf(cg, val->rtype, name, sizeof name);
    } else {
        named = val->widen_float
                    ? snprintf(tok, sizeof tok, "f64") > 0
                    : ct_token_buf(cg, val->rtype, tok, sizeof tok);
        named = named && snprintf(name, sizeof name, "velo_cgopt_%s", tok) > 0;
    }
    if (!named) {
        cg_fail(cg, val, VELO_CG_UNSUPPORTED,
                "an optional element could not be named natively");
        return cx_text(cg, "(int64_t)0");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "cell(velo__arena, ",
                     name));
    cx_push(cg, seq, lower_native_expr_to(cg, mod, val, CT_OPTIONAL));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* Lower @p val wrapped so it can be stored in a container's int64 slot, given
 * the slot's declared type @p slot_ct. A float is bit-reinterpreted into the
 * slot (a double is 64 bits) via velo_cg_f64_to_slot; a by-pointer value stores
 * its pointer as int64; int/bool/enum store as-is. The float decision uses the
 * SLOT type, not ctype_of(val): an int element in a List[float] is widened to a
 * double by the expression lowering, so it still needs the bit-reinterpret. */
cx_node_t *
lower_slot_store(cg_t *cg, uint16_t mod, cg_ctype_t slot_ct,
                 const velo_ast_node_t *val)
{
    return lower_slot_store_in(cg, mod, slot_ct, val, NULL);
}

cx_node_t *
lower_slot_store_in(cg_t *cg, uint16_t mod, cg_ctype_t slot_ct,
                    const velo_ast_node_t *val, const char *ll)
{
    if (ll != NULL && (slot_ct == CT_OPTIONAL || slot_ct == CT_TUPLE ||
                       slot_ct == CT_ERRUNION)) {
        cg_fail(cg, val, VELO_CG_UNSUPPORTED,
                "internal: a long-lived store of an optional, tuple or "
                "stored-result element has no long-lived cell");
        return cx_text(cg, "(int64_t)0");
    }
    if (slot_ct == CT_FLOAT) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "velo_cg_f64_to_slot("));
        cx_push(cg, seq, lower_native_expr(cg, mod, val));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (ct_slot_cell(slot_ct)) {
        if (slot_ct == CT_OPTIONAL) {
            return lower_optional_slot_store(cg, mod, val);
        }
        if (slot_ct == CT_ERRUNION) {
            /* Untyped: only an already-union value knows its union; every
             * other store names the slot's (lower_container_store,
             * lower_slot_store_as). */
            if (ctype_of(val) != CT_ERRUNION) {
                cg_fail(cg, val, VELO_CG_UNSUPPORTED,
                        "internal: an untyped store of a value into a "
                        "stored-result slot");
                return cx_text(cg, "(int64_t)0");
            }
            return lower_slot_store_eu(cg, mod, val->rtype, val);
        }
        if (slot_ct == CT_TUPLE) {
            /* Mint an arena copy of the by-value shape; the slot keeps the
             * pointer. The shape name comes from the VALUE's recorded type
             * (assignability made it the slot's shape). */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "(int64_t)"));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL,
                                 val->rtype, CT_TUPLE, NULL));
            cx_push(
                cg, seq,
                cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "new(velo__arena, "));
            cx_push(cg, seq, lower_native_expr(cg, mod, val));
            cx_push(cg, seq, cx_text(cg, ")"));
            return seq;
        }
        /* ct_is_cgproto(slot_ct) — a sum/protocol element (LG-S2). Mint an
         * arena cell holding the WIDENED {tag, obj} pair:
         * lower_native_expr_to (not lower_native_expr) performs the
         * struct->sum/protocol widening and the None spelling
         * ({VELO_CGPROTO_NONE_TAG, NULL}) the same way a plain `s: Shape = v`
         * local does — every store mints a FRESH cell, never overwriting one
         * in place (DEC-LG-6: a slice/dup shares cells by raw slot copy, so
         * an in-place write would mutate every alias). */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_textf(cg, "(int64_t)velo_cgproto_cell(%s, ",
                         ll != NULL ? ll : "velo__arena"));
        cx_push(cg, seq, lower_native_expr_to(cg, mod, val, slot_ct));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (ct_is_ptr(slot_ct)) {
        /* Through lower_native_expr_to, the one typed-slot coercion seam:
         * a None-typed CALL into a STRUCT slot
         * (`xs.append(noop(1))`, `m["a"] = noop(2)`) is a `void` call, which
         * `(int64_t)` cannot cast; the seam spells it `(call, NULL)`
         * (none_call_fills_slot). Every other value lowers as before. */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "(int64_t)"));
        cx_push(cg, seq, lower_native_expr_to(cg, mod, val, slot_ct));
        return seq;
    }
    return lower_native_expr(cg, mod, val);
}

/* @ref lower_container_store (codegen_expr_internal.h). */
cx_node_t *
lower_container_store(cg_t *cg, uint16_t mod, const velo_ast_node_t *container,
                      const velo_ast_node_t *val, const char *ll)
{
    cg_ctype_t ect = container_elem_ctype(container);
    const struct velo_lang_type *ct = tsubst_resolve(container->rtype);
    if (ect == CT_ERRUNION && ct != NULL && ll == NULL) {
        return lower_slot_store_eu(cg, mod, ct->elem, val);
    }
    return lower_slot_store_in(cg, mod, ect, val, ll);
}

/* @ref lower_slot_store_as (codegen_expr_internal.h). */
cx_node_t *
lower_slot_store_as(cg_t *cg, uint16_t mod, const velo_ast_node_t *typed,
                    const velo_ast_node_t *val)
{
    if (ctype_of(typed) == CT_ERRUNION) {
        return lower_slot_store_eu(cg, mod, typed->rtype, val);
    }
    return lower_slot_store(cg, mod, ctype_of(typed), val);
}

/* @ref lower_slot_store_eu (codegen_expr_internal.h). */
cx_node_t *
lower_slot_store_eu(cg_t *cg, uint16_t mod, const struct velo_lang_type *ut,
                    const velo_ast_node_t *val)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "(int64_t)"));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_eu_cname, mod, NULL, NULL, ut, CT_ERRUNION,
                         NULL));
    cx_push(cg, seq,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "new(velo__arena, "));
    cx_push(cg, seq, lower_eu_value(cg, mod, ut, val));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

static void
emit_slot_store(cg_t *cg, uint16_t mod, cg_ctype_t slot_ct,
                const velo_ast_node_t *val)
{
    cx_write(cg, lower_slot_store(cg, mod, slot_ct, val));
}

/* Prefix/suffix wrapping a container GET expression (node @p n) so its int64
 * slot result reads back as the element/value type: a float is
 * bit-reinterpreted out of the slot; a by-pointer value is cast back to its C
 * type. The access node's own type is the element type (no widening on read),
 * so use ctype_of. The pair stays split (not one wrapping function) because
 * the GET between them is built by the caller. */
cx_node_t *
lower_slot_read_open(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t ct = ctype_of(n);
    if (ct == CT_FLOAT) {
        return cx_text(cg, "velo_cg_slot_to_f64(");
    }
    if (ct_slot_cell(ct)) {
        if (ct == CT_OPTIONAL) {
            char name[192];
            if (!opt_cname_buf(cg, n->rtype, name, sizeof name)) {
                cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                        "an optional element could not be named");
                return cx_text(cg, "(");
            }
            return cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "slot_get(",
                            name);
        }
        if (ct == CT_ERRUNION) {
            /* A minted pointer to the union, as a tuple's. */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "(*("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_eu_cname, mod, NULL, NULL,
                                 n->rtype, CT_ERRUNION, NULL));
            cx_push(cg, seq, cx_text(cg, " *)"));
            return seq;
        }
        if (ct == CT_TUPLE) {
            /* The slot holds a minted pointer; the read derefs back to the
             * value: (*(velo_cgtupN_… *)<get>) — closed by read_close. */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "(*("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL,
                                 n->rtype, CT_TUPLE, NULL));
            cx_push(cg, seq, cx_text(cg, " *)"));
            return seq;
        }
        /* ct_is_cgproto(ct) — velo_cgproto_slot_get guards a 0 slot (an
         * OOM-latched cell or an already-latched OOM/bounds read) as the
         * None pair instead of dereferencing it (DEC-LG-7); closed by
         * read_close's matching ")" . */
        return cx_text(cg, "velo_cgproto_slot_get(");
    }
    if (ct_is_ptr(ct)) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, expr_struct(n), NULL,
                             n->rtype, (int)ct, NULL));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    return cx_text_n(cg, "", 0);
}

cx_node_t *
lower_slot_read_close(cg_t *cg, const velo_ast_node_t *n)
{
    bool paren = ctype_of(n) == CT_FLOAT || ct_slot_cell(ctype_of(n));
    return cx_text_n(cg, paren ? ")" : "", paren ? 1 : 0);
}

/* @ref lower_none_value_test (codegen_expr_internal.h). */
cx_node_t *
lower_none_value_test(cg_t *cg, const velo_ast_node_t *pat, cx_node_t *val)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, val);
    cx_push(cg, seq,
            cx_text(cg, ct_is_cgproto(ctype_of(pat)) ? ".velo__obj == NULL"
                                                     : " == NULL"));
    return seq;
}

/* The list pointer at @p b. */
static cx_node_t *
seq_base(cg_t *cg, const cg_seq_base_t *b)
{
    return b->fn != NULL ? b->fn(cg, b->ctx)
                         : cx_textf(cg, "velo__match%u", b->mid);
}

/* The k-th slot of the list at @p b. */
static cx_node_t *
seq_slot(cg_t *cg, const cg_seq_base_t *b, size_t k)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, seq_base(cg, b));
    cx_push(cg, seq, cx_textf(cg, "->velo__items[%zu]", k));
    return seq;
}

/* The test that the list at @p b holds @p n elements. */
static cx_node_t *
seq_len_test(cg_t *cg, const cg_seq_base_t *b, size_t n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, seq_base(cg, b));
    cx_push(cg, seq, cx_textf(cg, "->velo__len == %zu", n));
    return seq;
}

/* @ref lower_seq_elem_literal_cmp (codegen_expr_internal.h). The match
 * condition testing a sequence pattern's LITERAL element against the k-th slot
 * of the list at base @p b: a str element compares by VALUE (velo_cgstr_eq over
 * the slot cast to velo_cgstr *), every other slot scalar (int/bool/enum, and a
 * float reinterpreted by slot_read) compares with a raw `==` — EXCEPT a
 * cross-enum literal element (native_pattern_lit_dead), which
 * folds to the constant `0` instead. The element SLOT is a plain `int64_t`
 * (no `enum`-vs-`enum` C type ever appears here, so this shape compiles
 * either way), but without the fold it would compare the raw ordinal and
 * could spuriously match a DIFFERENT enum's same-ordinal member — a
 * cross-backend DIVERGENCE from the VM's own fold (compiler.c's
 * pattern_never_matches applies identically to every element of a sequence
 * pattern), not a compile failure, so this is silent unless caught here.
 * Shared by the sync (lower_list_match_arm) and async
 * (emit_async_seq_arm_test) list-arm emitters, so their element tests cannot
 * drift; the gate (native_list_pattern_ok) admits exactly these literal
 * element types. */
cx_node_t *
lower_seq_elem_literal_cmp(cg_t *cg, uint16_t mod, const velo_ast_node_t *sub,
                           const cg_seq_base_t *b, size_t k)
{
    if (native_pattern_lit_dead(sub)) {
        return cx_text(cg, "0"); /* provably never matches */
    }
    if (pattern_is_none_literal(sub)) {
        cx_node_t *slot = cx_seq(cg);
        cx_push(cg, slot, lower_slot_read_open(cg, mod, sub));
        cx_push(cg, slot, seq_slot(cg, b, k));
        cx_push(cg, slot, lower_slot_read_close(cg, sub));
        return lower_none_value_test(cg, sub, slot);
    }
    cx_node_t *seq = cx_seq(cg);
    bool is_str = ctype_of(sub->a) == CT_STRING;
    if (is_str) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_eq("));
    }
    cx_push(cg, seq, lower_slot_read_open(cg, mod, sub->a));
    cx_push(cg, seq, seq_slot(cg, b, k));
    cx_push(cg, seq, lower_slot_read_close(cg, sub->a));
    cx_push(cg, seq, cx_text(cg, is_str ? ", " : " == "));
    cx_push(cg, seq, lower_native_expr(cg, mod, sub->a));
    if (is_str) {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    return seq;
}

/* @ref lower_or_alts_cond (codegen_expr_internal.h). */
cx_node_t *
lower_or_alts_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *orp,
                   cg_or_alt_cond_fn alt_fn, const void *ctx)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    for (size_t i = 0; i < orp->items.count; i++) {
        const velo_ast_node_t *alt = orp->items.items[i];
        if (i > 0) {
            cx_push(cg, seq, cx_text(cg, " || "));
        }
        cx_push(cg, seq,
                alt->aux == VELO_AST_PAT_WILDCARD
                    ? cx_text(cg, "1")
                    : alt_fn(cg, mod, alt, i, ctx));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* Does pattern @p pat bind a name (a capture at any depth)? An or-pattern's
 * alternatives all bind the same names (the checker), so one that binds needs
 * lower_or_alt_binds' chain. */
static bool
or_pattern_binds(const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        return true;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (or_pattern_binds(pat->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* @ref lower_or_alt_binds (codegen_expr_internal.h). */
void
lower_or_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                   const velo_ast_node_t *orp, cg_or_alt_cond_fn cond_fn,
                   cg_or_alt_bind_fn bind_fn, const void *ctx)
{
    if (!or_pattern_binds(orp)) {
        return;
    }
    for (size_t i = 0; i < orp->items.count; i++) {
        const velo_ast_node_t *alt = orp->items.items[i];
        cx_push(cg, seq, cx_indent(cg));
        if (i > 0) {
            cx_push(cg, seq, cx_text(cg, "} else "));
        }
        if (i + 1 < orp->items.count) {
            cx_push(cg, seq, cx_text(cg, "if ("));
            cx_push(cg, seq, cx_unparen(cond_fn(cg, mod, alt, i, ctx)));
            cx_push(cg, seq, cx_text(cg, ") "));
        }
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        bind_fn(cg, mod, seq, alt, ctx);
        cg->indent--;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* The element at slot @c k of the list at @c base that a nested sequence
 * pattern @c pat walks, read back at its type: a list-represented element (a
 * same-typed tuple or a List) as the inner list's pointer, a mixed tuple as
 * its by-value struct. */
typedef struct {
    const cg_seq_base_t *base;
    size_t k;
    const velo_ast_node_t *pat;
    uint16_t mod;
} seq_nested_loc_t;

static cx_node_t *
seq_nested_base(cg_t *cg, const void *ctx)
{
    const seq_nested_loc_t *nl = ctx;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, lower_slot_read_open(cg, nl->mod, nl->pat));
    cx_push(cg, seq, seq_slot(cg, nl->base, nl->k));
    cx_push(cg, seq, lower_slot_read_close(cg, nl->pat));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* The k-th slot of the list at @c base: the position a list element's
 * alternative tests. */
typedef struct {
    const cg_seq_base_t *base;
    size_t k;
} seq_elem_pos_t;

static cx_node_t *
seq_elem_alt_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *alt,
                  size_t idx, const void *ctx)
{
    (void)idx;
    const seq_elem_pos_t *pos = ctx;
    if (alt->aux != VELO_AST_PAT_SEQUENCE) {
        return lower_seq_elem_literal_cmp(cg, mod, alt, pos->base, pos->k);
    }
    /* A tuple alternative (`[(1, s) | (2, s)]`, the gate's
     * native_or_pos_ok) over the element's slot: a same-typed tuple's
     * (list-represented) through the list emitter, a mixed one's tuple
     * conjuncts. */
    const seq_nested_loc_t nl = {pos->base, pos->k, alt, mod};
    const cg_seq_base_t nb = {0, seq_nested_base, &nl};
    cx_node_t *seq = cx_seq(cg);
    if (ctype_of(alt) != CT_TUPLE) {
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_list_seq_cond_at(cg, mod, alt, &nb));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "(1"));
    lower_list_tuple_elem_conds(cg, mod, seq, alt, &nb);
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* lower_or_alt_binds' binds of one alternative at a list element: a tuple
 * alternative's captures (same-typed or mixed); a literal binds nothing. */
static void
seq_elem_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                   const velo_ast_node_t *alt, const void *ctx)
{
    const seq_elem_pos_t *pos = ctx;
    if (alt->aux != VELO_AST_PAT_SEQUENCE) {
        return;
    }
    const seq_nested_loc_t nl = {pos->base, pos->k, alt, mod};
    const cg_seq_base_t nb = {0, seq_nested_base, &nl};
    if (ctype_of(alt) != CT_TUPLE) {
        lower_list_seq_binds_at(cg, mod, seq, alt, &nb);
        return;
    }
    lower_list_tuple_elem_binds(cg, mod, seq, alt, &nb);
}

/* @ref lower_seq_elem_cond (codegen_expr_internal.h). */
cx_node_t *
lower_seq_elem_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *sub,
                    const cg_seq_base_t *b, size_t k)
{
    if (sub->aux != VELO_AST_PAT_OR) {
        return lower_seq_elem_literal_cmp(cg, mod, sub, b, k);
    }
    seq_elem_pos_t pos = {b, k};
    return lower_or_alts_cond(cg, mod, sub, seq_elem_alt_cond, &pos);
}

/* lower_or_alts_cond's test for one sequence alternative of an or over a
 * list-represented subject (the list at base *ctx): its length and element
 * tests, parenthesized. */
static cx_node_t *
list_alt_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *alt, size_t idx,
              const void *ctx)
{
    (void)idx;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, lower_list_seq_cond_at(cg, mod, alt, ctx));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* lower_or_alt_binds' binds of one such alternative. */
static void
list_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
               const velo_ast_node_t *alt, const void *ctx)
{
    lower_list_seq_binds_at(cg, mod, seq, alt, ctx);
}

/* @ref lower_list_seq_cond_at (codegen_expr_internal.h). */
cx_node_t *
lower_list_seq_cond_at(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                       const cg_seq_base_t *b)
{
    if (pat->aux == VELO_AST_PAT_OR) {
        return lower_or_alts_cond(cg, mod, pat, list_alt_cond, b);
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, seq_len_test(cg, b, pat->items.count));
    for (size_t k = 0; k < pat->items.count; k++) {
        const velo_ast_node_t *sub = pat->items.items[k];
        if (sub->aux == VELO_AST_PAT_LITERAL || sub->aux == VELO_AST_PAT_OR) {
            cx_push(cg, seq, cx_text(cg, " && "));
            cx_push(cg, seq, lower_seq_elem_cond(cg, mod, sub, b, k));
        } else if (sub->aux == VELO_AST_PAT_SEQUENCE) {
            const seq_nested_loc_t nl = {b, k, sub, mod};
            const cg_seq_base_t nb = {0, seq_nested_base, &nl};
            if (ctype_of(sub) == CT_TUPLE) {
                lower_list_tuple_elem_conds(cg, mod, seq, sub, &nb);
            } else {
                cx_push(cg, seq, cx_text(cg, " && "));
                cx_push(cg, seq, lower_list_seq_cond_at(cg, mod, sub, &nb));
            }
        }
    }
    return seq;
}

/* @ref lower_list_seq_cond (codegen_expr_internal.h). */
cx_node_t *
lower_list_seq_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                    unsigned mid)
{
    const cg_seq_base_t b = {mid, NULL, NULL};
    return lower_list_seq_cond_at(cg, mod, pat, &b);
}

/* @ref lower_list_seq_binds_at (codegen_expr_internal.h). */
void
lower_list_seq_binds_at(cg_t *cg, uint16_t mod, cx_node_t *seq,
                        const velo_ast_node_t *pat, const cg_seq_base_t *b)
{
    if (pat->aux == VELO_AST_PAT_OR) {
        lower_or_alt_binds(cg, mod, seq, pat, list_alt_cond, list_alt_binds, b);
        return;
    }
    for (size_t k = 0; k < pat->items.count; k++) {
        const velo_ast_node_t *sub = pat->items.items[k];
        if (sub->aux == VELO_AST_PAT_CAPTURE) {
            /* Read the int64 slot back as the element's typed value: an
             * int/bool/enum directly, a float bit-reinterpreted, a str/struct
             * pointer cast -- the capture local is declared at that type
             * (the checker stamped it; native_local_type reads it). */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, lower_match_capture_target(cg, sub));
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq, lower_slot_read_open(cg, mod, sub));
            cx_push(cg, seq, seq_slot(cg, b, k));
            cx_push(cg, seq, lower_slot_read_close(cg, sub));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        } else if (sub->aux == VELO_AST_PAT_SEQUENCE) {
            const seq_nested_loc_t nl = {b, k, sub, mod};
            const cg_seq_base_t nb = {0, seq_nested_base, &nl};
            if (ctype_of(sub) == CT_TUPLE) {
                lower_list_tuple_elem_binds(cg, mod, seq, sub, &nb);
            } else {
                lower_list_seq_binds_at(cg, mod, seq, sub, &nb);
            }
        } else if (sub->aux == VELO_AST_PAT_OR) {
            const seq_elem_pos_t pos = {b, k};
            lower_or_alt_binds(cg, mod, seq, sub, seq_elem_alt_cond,
                               seq_elem_alt_binds, &pos);
        }
    }
}

/* @ref lower_list_seq_binds (codegen_expr_internal.h). */
void
lower_list_seq_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                     const velo_ast_node_t *pat, unsigned mid)
{
    const cg_seq_base_t b = {mid, NULL, NULL};
    lower_list_seq_binds_at(cg, mod, seq, pat, &b);
}

/* The named decline of a type the native print renderer has no arm for
 * (render_type_ok's default): one CG_DECLINE reason per shape, so
 * `--why-not-native` says WHICH value cannot be printed natively rather than
 * only the statement's line (docs/rendering-convergence-
 * design.md §3.5). */
static bool
render_decline_shape(const velo_ast_node_t *site,
                     const struct velo_lang_type *ty)
{
    switch (ty != NULL ? ty->kind : VELO_LT_ANY) {
    case VELO_LT_PROTOCOL:
        return CG_DECLINE(site, "print of a protocol value does not lower "
                                "natively");
    case VELO_LT_RANGE:
        return CG_DECLINE(site, "print of a range does not lower natively");
    case VELO_LT_CHAN:
        return CG_DECLINE(site, "print of a channel does not lower natively");
    case VELO_LT_FUTURE:
        return CG_DECLINE(site, "print of a future does not lower natively");
    case VELO_LT_FILE:
        return CG_DECLINE(site, "print of a File does not lower natively");
    case VELO_LT_SOCKET:
        return CG_DECLINE(site, "print of a socket does not lower natively");
    case VELO_LT_NONE:
        return CG_DECLINE(site, "print of a None-typed expression (other "
                                "than the literal None) does not lower "
                                "natively");
    default:
        return CG_DECLINE(site, "print of a value of this type does not lower "
                                "natively");
    }
}

bool
str_render_ct(cg_ctype_t at)
{
    return at == CT_LIST_I64 || at == CT_SET_I64 || at == CT_SET_STR ||
           at == CT_SET_STRUCT || at == CT_DICT_SI || at == CT_DICT_II ||
           at == CT_DICT_STRUCT || at == CT_SUM || at == CT_TUPLE;
}

bool
str_render_shape(const struct velo_lang_type *ty)
{
    ty = tsubst_resolve(ty);
    if (ty != NULL && ty->kind == VELO_LT_OPTIONAL) {
        ty = tsubst_resolve(ty->elem);
    }
    return ty != NULL && (ty->kind == VELO_LT_LIST || ty->kind == VELO_LT_SET ||
                          ty->kind == VELO_LT_DICT || ty->kind == VELO_LT_SUM ||
                          ty->kind == VELO_LT_TUPLE);
}

/* True for a value the native print renderer handles directly (no boxing): a
 * scalar/string/enum, or a list/set/dict/tuple/struct/sum whose element/value/
 * position types are themselves renderable. THE GATE OF the print lowering:
 * every shape it admits has a render descriptor (codegen_render_desc.c's
 * rd_intern) and a slot form (print_arg_slot) -- a shape either cannot name
 * is declined HERE, never cg_fail'd there (the gate-admits-what-the-emitter-
 * refuses class, CLAUDE.md). Every `false` is a named CG_DECLINE at @p site
 * (the print argument), so `--why-not-native` names the render shape. */
bool
render_type_ok(const cg_t *cg, cg_ctype_t ct, const struct velo_lang_type *ty,
               const velo_ast_node_t *site)
{
    switch (ct) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_STRING:
    case CT_ENUM:
    case CT_SET_I64: /* int elements */
    case CT_SET_STR: /* str elements, rendered like a list's */
    case CT_FUNC:    /* `<function>`, the oracle's opaque form */
        return true;
    case CT_LIST_I64: {
        const struct velo_lang_type *elem =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        return render_type_ok(cg, ctype_of_type(elem), elem, site);
    }
    case CT_OPTIONAL: {
        /* the payload's rendering, or `None` (rd_optional) */
        const struct velo_lang_type *pt =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        return render_type_ok(cg, ctype_of_type(pt), pt, site);
    }
    case CT_DICT_SI: {
        const struct velo_lang_type *val =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        return render_type_ok(cg, ctype_of_type(val), val, site);
    }
    case CT_TUPLE: {
        /* A heterogeneous tuple renders list-style ([p0, p1] — the VM's
         * render.h walker convention) with each position by ITS OWN type; every
         * position must be renderable, AND the emitter must be able to NAME
         * the by-value shape (tup_cname_buf: its temp, and its descriptor's
         * offsetof / sizeof tables, rd_tuple). A sum / generic-struct
         * position has no token in the shared namer (ct_token_buf) today
         * (a NESTED tuple does), so such a tuple declines here
         * (su01) rather than failing the emit. */
        if (ty == NULL || ty->elems == NULL || ty->nelems == 0) {
            return CG_DECLINE(site, "print of a tuple with no recorded "
                                    "positions does not lower natively");
        }
        char tname[CG_CNAME_BUF_MAX];
        if (!tup_cname_buf(cg, ty, tname, sizeof tname)) {
            return CG_DECLINE(site, "print of a tuple with a position the "
                                    "native tuple namer cannot name (a sum, "
                                    "container, nested tuple, generic or "
                                    "non-copyable struct) does not lower "
                                    "natively");
        }
        for (uint32_t i = 0; i < ty->nelems; i++) {
            const struct velo_lang_type *pos = tsubst_resolve(ty->elems[i]);
            if (!render_type_ok(cg, ctype_of_type(pos), pos, site)) {
                return false;
            }
        }
        return true;
    }
    case CT_DICT_II:
    case CT_DICT_STRUCT: {
        /* An int-slot-keyed dict: the KEY renders through its real type (an
         * enum as its text — the enum print convention — a char as
         * its quoted UTF-8 form, a bool as `true`/`false`, a STRUCT key via
         * its __str__ / opaque form), so both halves must be renderable. */
        const struct velo_lang_type *key =
            ty != NULL ? tsubst_resolve(ty->key) : NULL;
        const struct velo_lang_type *val =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        return render_type_ok(cg, ctype_of_type(key), key, site) &&
               render_type_ok(cg, ctype_of_type(val), val, site);
    }
    case CT_STRUCT:
        /* A struct always renders: through its `__str__` method, or the opaque
         * `#<Name>` form. There is no field recursion any more, so a recursive
         * struct type is renderable too (the old field-walk that rejected
         * cycles is gone). Only the type name is needed — EXCEPT an opaque
         * `@extern` handle, a bare foreign pointer with no string form: a
         * program that renders one (nested in a printed collection — a direct
         * print/str is already a checker error) declines to native-compile
         * rather than spell the wrong C type; and a `__str__` with no plain
         * symbol (struct_parking_str), which the render cannot call. */
        if (ty == NULL || ty->sdecl == NULL) {
            return CG_DECLINE(site, "print of a struct with no resolved "
                                    "declaration does not lower natively");
        }
        if (ty->sdecl->flag) {
            return CG_DECLINE(site, "print of an opaque @extern handle "
                                    "nested in a container does not lower "
                                    "natively");
        }
        if (struct_parking_str(cg, ty->sdecl) != NULL) {
            return CG_DECLINE(site, "print of a struct whose `__str__` has "
                                    "no plain symbol (it lowers only as a "
                                    "state-machine run_fn)");
        }
        return true;
    case CT_SET_STRUCT: {
        /* A struct set renders like a list — each element (a struct) through
         * its `__str__` / the opaque form. */
        const struct velo_lang_type *elem =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        return render_type_ok(cg, ctype_of_type(elem), elem, site);
    }
    case CT_SUM: {
        /* A sum value (LG-S2) renders one variant per runtime tag, each
         * itself a struct; a variant whose `__str__` has no plain symbol
         * declines (struct_parking_str). PROVIDED @p ty actually
         * names a sum (sum_decl_of_type != NULL); a bare `any` has no such
         * decl and stays declined (unreachable for a checked program today —
         * see the codebase's own "no boxing" invariant — but this keeps the
         * emitter's cg_fail an unreachable defensive arm rather than a real
         * decline path with no gate). CT_PROTOCOL is deliberately NOT here:
         * protocol printing is LG-S4's own census, not this slice's. */
        const velo_ast_node_t *sum = sum_decl_of_type(ty);
        if (sum == NULL) {
            return CG_DECLINE(site, "print of a value of no named sum type "
                                    "does not lower natively");
        }
        for (size_t i = 0; i < sum->items.count; i++) {
            const velo_ast_node_t *v = sum->items.items[i];
            const velo_ast_node_t *vs =
                find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
            if (struct_parking_str(cg, vs) != NULL) {
                return CG_DECLINE(site, "print of a sum with a variant whose "
                                        "`__str__` has no plain symbol");
            }
        }
        return true;
    }
    default:
        return render_decline_shape(site, ty);
    }
}

/* CG_SLOT_USER_NAME_MAX/_STRUCT_SUFFIX_MAX/_CAST_MAX/_EXPR_MAX are declared
 * in codegen_expr_internal.h (their own doc comment lives there) —
 * codegen_stmt.c sizes its own slot-expression buffers with CG_SLOT_EXPR_MAX,
 * which is derived from the other three. */

/* Write the C pointer cast for a by-pointer element type into @p buf (empty for
 * a directly-stored int/bool/enum), so a 64-bit list slot can be read back. A
 * struct cast carries the monomorphized suffix (struct_suffix_str) so a
 * multiply-instantiated generic struct element casts to its specialization.
 * Size @p buf CG_SLOT_CAST_MAX. */
static void
cg_slot_cast(char *buf, size_t n, cg_t *cg, cg_ctype_t ct,
             const struct velo_lang_type *ty)
{
    switch (ct) {
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
        snprintf(buf, n, "(velo_list_i64 *)");
        break;
    case CT_STRING:
        snprintf(buf, n, "(velo_cgstr *)");
        break;
    case CT_DICT_SI:
        snprintf(buf, n, "(velo_cgdict *)");
        break;
    case CT_DICT_II:
    case CT_DICT_STRUCT:
        snprintf(buf, n, "(velo_cgdict_ii *)");
        break;
    case CT_STRUCT: {
        char suffix[CG_SLOT_STRUCT_SUFFIX_MAX];
        struct_suffix_str(suffix, sizeof suffix, cg, ty);
        char nm[CG_SLOT_USER_NAME_MAX];
        nm[0] = '\0';
        if (ty != NULL && ty->sdecl != NULL) {
            user_name_str(nm, sizeof nm, cg, cg->user_prefix, ty->sdecl);
        } else {
            snprintf(nm, sizeof nm, "%s", cg->user_prefix);
        }
        snprintf(buf, n, "(struct %s%s *)", nm, suffix);
        break;
    }
    default:
        buf[0] = '\0';
        break;
    }
}

/* Format the C expression reading container slot @p slot back as a value of
 * @p ct. A FLOAT slot is bit-REINTERPRETED (velo_cg_slot_to_f64 — a cast
 * would value-convert the raw bits and print e.g. 4.6e+18 for 1.5, the exact
 * divergence a review caught when the II dict render arm landed); a
 * by-pointer type is cast to its C type (cg_slot_cast); an int-valued kind
 * reads straight. (The print render arms read through render.h's walker;
 * codegen_stmt.c's keyed read is the remaining caller.) */
void
cg_slot_expr(char *buf, size_t n, cg_t *cg, cg_ctype_t ct,
             const struct velo_lang_type *ty, const char *slot)
{
    if (ct == CT_FLOAT) {
        snprintf(buf, n, "velo_cg_slot_to_f64(%s)", slot);
        return;
    }
    if (ct == CT_TUPLE) {
        /* A minted-pointer slot derefs back to the by-value shape. An
         * unnameable shape is a hard fail like the sibling arms — the
         * fallthrough's empty cast would splice the raw int64 slot where a
         * by-value shape is expected. */
        char tname[CG_CNAME_BUF_MAX];
        if (ty != NULL && tup_cname_buf(cg, ty, tname, sizeof tname)) {
            snprintf(buf, n, "(*(%s *)%s)", tname, slot);
            return;
        }
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a tuple shape could not be named for a slot read");
        buf[0] = '\0';
        return;
    }
    if (ct == CT_OPTIONAL) {
        char oname[192];
        if (ty != NULL && opt_cname_buf(cg, ty, oname, sizeof oname)) {
            snprintf(buf, n, "%s" VELO_MANGLE_JOINT_INTERNAL "slot_get(%s)",
                     oname, slot);
            return;
        }
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "an optional could not be named for a slot read");
        buf[0] = '\0';
        return;
    }
    if (ct_is_cgproto(ct)) {
        /* Same cell-deref rule as every other slot-cell reader, guarded
         * against a 0 slot. The render arm's own `#Name` text
         * comes from the pair's tag, dispatched where the pair is consumed —
         * this only recovers the pair itself. */
        snprintf(buf, n, "velo_cgproto_slot_get(%s)", slot);
        return;
    }
    char cast[CG_SLOT_CAST_MAX];
    cg_slot_cast(cast, sizeof cast, cg, ct, ty);
    snprintf(buf, n, "%s%s", cast, slot);
}

/* The C name of enum @p edecl's string form -- the hand-written `__str__`
 * method or the minted name task -- or NULL for no enum declaration (which
 * renders its integer). The answer to "which one" is
 * velo_lang_enum_str_form, the predicate the checker and the VM share; this
 * only spells the callee. A form the predicate promises but the program lacks
 * declines the whole emit (cg_fail), never a call to a missing symbol. */
cx_node_t *
enum_str_callee(cg_t *cg, const velo_ast_node_t *edecl)
{
    velo_enum_str_form_t form = velo_lang_enum_str_form(edecl);
    if (form == VELO_ENUM_STR_METHOD) {
        return cx_member_cname(cg, cg->user_prefix, edecl->mod_id, edecl,
                               "__str__", 7);
    }
    if (form == VELO_ENUM_STR_NAME_TASK) {
        char minted[512];
        int n =
            velo_mangle_derived_task(minted, sizeof minted, edecl->text,
                                     edecl->text_len, edecl->mod_id, "name");
        /* A direct scan, NOT find_task_by_name: that one memoizes the BORROWED
         * name pointer, and `minted` is a stack buffer (ASan:
         * stack-use-after-return). A derived task is reachable from every
         * module by its flat name, so no scope check is needed. */
        const velo_ast_node_t *task = NULL;
        for (size_t i = 0;
             n > 0 && (size_t)n < sizeof minted && i < cg->prog->items.count;
             i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (d->kind == VELO_AST_TASK_DECL && d->derived &&
                d->text_len == (uint32_t)n &&
                memcmp(d->text, minted, (size_t)n) == 0) {
                task = d;
                break;
            }
        }
        if (task == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "an enum's derived name task is missing for a container "
                    "render");
            return NULL;
        }
        return cx_delegate2(cg, cx_emit_user_name_pfx, task->mod_id, task,
                            cg->user_prefix, NULL, 0, NULL);
    }
    return NULL;
}

/* The 8-byte SLOT a print argument's temp @p tmp (ctype @p ct) hands the
 * walker (velo/lang/render.h) -- slot.h's rule, the form the
 * same value takes inside a container: an int / bool / char / enum as its
 * value, a float by its IEEE bits, a str / list / set / dict / struct as its
 * pointer, and a BY-VALUE tuple record or sum cell (velo_cgproto) by its
 * temp's ADDRESS -- the walker reads a tuple's positions at the
 * descriptor's offsets and widths, a cell's tag and object at their words
 * (§4.1 gap (b)). A function value renders `<function>` without reading the
 * slot; the comma keeps its temp read (set-but-unused is fatal under the
 * parity flags). Spelled into @p buf (CG_SLOT_EXPR_MAX);
 * false for a ctype render_type_ok never admits. */
static bool
print_arg_slot(char *buf, size_t n, cg_ctype_t ct, const char *tmp)
{
    switch (ct) {
    case CT_INT:
    case CT_ENUM:
    case CT_BOOL:
        snprintf(buf, n, "(int64_t)(%s)", tmp);
        return true;
    case CT_FLOAT:
        snprintf(buf, n, "velo_cg_f64_to_slot(%s)", tmp);
        return true;
    case CT_STRING:
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
    case CT_STRUCT:
        snprintf(buf, n, "(int64_t)(uintptr_t)(%s)", tmp);
        return true;
    case CT_TUPLE:
    case CT_SUM:
    case CT_OPTIONAL:
        snprintf(buf, n, "(int64_t)(uintptr_t)&%s", tmp);
        return true;
    case CT_FUNC:
        snprintf(buf, n, "((void)%s, (int64_t)0)", tmp);
        return true;
    default:
        return false;
    }
}

/* `print(…, flush=True)`'s flush, after the line and guarded by the site's
 * `velo__pfl`, settled the way the unit's print helper settles its write
 * (rd_emit_print_def's arms): a line that faulted flushes nothing. */
static cx_node_t *
print_flush_call(cg_t *cg, bool has_file)
{
    const char *pf = has_file ? "velo__pf" : "NULL";
    if (cg->native_has_pipe) {
        return cx_textf(cg,
                        "if (velo__pfl) { velo_cg_print_flush_park(%s, "
                        "velo__err); }\n",
                        pf);
    }
    if (cg->native_has_files || cg->native_has_fallible) {
        return cx_textf(cg,
                        "if (velo__pfl) { velo_cg_print_flush(%s, "
                        "velo__err); }\n",
                        pf);
    }
    if (cg->lib_mode) {
        return cx_text(cg, "if (velo__pfl) { "
                           "(void)velo_lang_print_flush(NULL); }\n");
    }
    return cx_text(cg, "if (velo__pfl && velo_lang_print_flush(NULL) == "
                       "VELO_STDIO_BROKEN) { velo_lang_print_broken_exit(); "
                       "}\n");
}

/* A print STATEMENT: evaluate each positional argument into
 * a typed temp first (single-evaluated, in order, then sep=, end=, file= and
 * flush=, or the keywords as written when that order shows), then -- only when
 * no argument faulted -- pack the temps as slots beside the indices of their
 * interned descriptors and make ONE call of the unit's print helper
 * (velo__render_print, codegen_render_desc.c), which renders the whole line
 * through the shared walker and writes it once. So print(fn()) evaluates fn()
 * once, and the line rule (space-separated, unquoted at the top level, a
 * newline), every spelling, the `__str__` fault contract (write NOTHING) and
 * line atomicity across cores (one fwrite) are render.h's and the helper's --
 * one copy, not one per site.
 */
cx_node_t *
lower_native_print_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    bool nopark = cg->native_has_pipe && cg_io_no_park(cg, n);
    if (cg->native_has_pipe && !cg->io_park_stmt && !nopark) {
        /* Bytes that pend here would have no drain behind them. */
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a print in a program with a pipe outside a park position");
        return NULL;
    }
    const velo_ast_node_t *file = NULL;
    const velo_ast_node_t *sep = NULL;
    const velo_ast_node_t *end = NULL;
    const velo_ast_node_t *flush = NULL;
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *kw = n->items.items[i];
        if (kw->kind != VELO_AST_KWARG) {
            continue;
        }
        if (kw->text_len == 4 && memcmp(kw->text, "file", 4) == 0) {
            file = kw->a;
        } else if (kw->text_len == 3 && memcmp(kw->text, "sep", 3) == 0) {
            sep = kw->a;
        } else if (kw->text_len == 3 && memcmp(kw->text, "end", 3) == 0) {
            end = kw->a;
        } else if (kw->text_len == 5 && memcmp(kw->text, "flush", 5) == 0) {
            flush = kw->a;
        }
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    size_t k = 0;
    size_t nvals = 0;
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *a = n->items.items[i];
        if (a->kind == VELO_AST_KWARG) {
            continue;
        }
        nvals++;
        if (a->kind == VELO_AST_NONE) {
            continue;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, expr_struct(a), NULL,
                             a->rtype, (int)ctype_of(a), NULL));
        cx_push(cg, seq, cx_textf(cg, "velo__pa%zu = ", k++));
        cx_push(cg, seq, lower_native_expr(cg, mod, a));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    /* The keywords after the values: `sep=` / `end=` the str objects (NULL
     * = the default), `file=` the target, `flush=` the bool. In that order,
     * or in the order written when that shows (velo_ast_kw_values_reorder,
     * the VM's rule). */
    const velo_ast_node_t *kwv[4] = {sep, end, file, flush};
    const velo_ast_node_t *kwo[4] = {NULL, NULL, NULL, NULL};
    if (velo_ast_kw_values_reorder(n, kwv, 4)) {
        size_t nk = 0;
        for (size_t i = 0; i < n->items.count && nk < 4; i++) {
            const velo_ast_node_t *kw = n->items.items[i];
            if (kw->kind == VELO_AST_KWARG) {
                kwo[nk++] = kw->a;
            }
        }
    } else {
        for (size_t q = 0; q < 4; q++) {
            kwo[q] = kwv[q];
        }
    }
    for (size_t q = 0; q < 4; q++) {
        const velo_ast_node_t *v = kwo[q];
        if (v == NULL) {
            continue;
        }
        cx_push(cg, seq, cx_indent(cg));
        if (v == file) {
            cx_push(cg, seq, cx_text(cg, "struct velo_lang_file *velo__pf = "));
        } else if (v == flush) {
            cx_push(cg, seq, cx_text(cg, "bool velo__pfl = "));
        } else {
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, expr_struct(v),
                                 NULL, v->rtype, (int)ctype_of(v), NULL));
            cx_push(cg, seq,
                    cx_text(cg, v == sep ? "velo__psep = " : "velo__pend = "));
        }
        cx_push(cg, seq, lower_native_expr(cg, mod, v));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    /* A print STATEMENT's observable side effect (the write) must not
     * happen once a sub-expression has faulted. The fault SOURCE here is an
     * ARGUMENT — a subscript, a divide, a fallible call (a user task, a
     * @native like bits.ushr, a runtime @extern) — evaluated above as part of
     * this one statement; the render that follows is "nested inside" the
     * statement exactly like a match arm under a faulting scrutinee, so the
     * enclosing statement's own fault edge (emitted AFTER it) has not been
     * reached to stop it. Without this guard native writes the default value
     * the faulting arg yielded (VM writes nothing) — a stdout DIVERGENCE.
     * All args are
     * evaluated first, then this ONE check gates the line, so
     * `print(a, xs[i], b)` writes neither `a` nor `b` when `xs[i]` faults —
     * matching the VM, which renders nothing once any arg faults.
     *
     * The gate is `native_has_fallible` ALONE — the same flag the outer
     * statement guard keys on, and for the same reason: it guards the
     * statement rather than the evaluation, so it needs no census of which
     * arg evaluations can set the latch (a syntactic node_has_fallible misses
     * a fallible CALL, which threads velo__err without a distinguishing node
     * kind — narrowing to it would leave a fault diverging). A fault INSIDE the
     * render (a `__str__`) is the helper's: it writes nothing of a faulted
     * line. */
    bool render_guard = cg->native_has_fallible;
    if (render_guard) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
        cg->indent++;
    }
    if (nvals > 0) {
        /* The slots, in argument order. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "const int64_t velo__ps[%zu] = {", nvals));
        k = 0;
        size_t j = 0;
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *a = n->items.items[i];
            if (a->kind == VELO_AST_KWARG) {
                continue;
            }
            char slot[CG_SLOT_EXPR_MAX];
            if (a->kind == VELO_AST_NONE) {
                snprintf(slot, sizeof slot, "0");
            } else {
                char tmp[32];
                snprintf(tmp, sizeof tmp, "velo__pa%zu", k++);
                if (!print_arg_slot(slot, sizeof slot, ctype_of(a), tmp)) {
                    /* render_type_ok admitted no such ctype: unreachable. */
                    cg_fail(cg, a, VELO_CG_UNSUPPORTED,
                            "print of this value type not supported by the "
                            "C backend");
                    return seq;
                }
            }
            cx_push(cg, seq, cx_textf(cg, "%s%s", j++ > 0 ? ", " : "", slot));
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
        /* ...and each one's descriptor, by its index in the unit's table
         * (the table is defined after the bodies, so a site holds indices,
         * never addresses). */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "static const uint32_t velo__px[%zu] = {", nvals));
        j = 0;
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *a = n->items.items[i];
            if (a->kind == VELO_AST_KWARG) {
                continue;
            }
            uint32_t id =
                a->kind == VELO_AST_NONE
                    ? cg_render_desc_none(cg)
                    : cg_render_desc_intern(cg, mod, ctype_of(a), a->rtype);
            if (id == UINT32_MAX) {
                return seq; /* latched */
            }
            cx_push(cg, seq, cx_textf(cg, "%s%uu", j++ > 0 ? ", " : "", id));
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cg->nopark_print_site = nopark;
    cx_push(cg, seq,
            cg_render_print_call(cg, file != NULL ? "velo__pf" : NULL,
                                 nvals > 0 ? "velo__px" : "NULL",
                                 nvals > 0 ? "velo__ps" : "NULL", nvals,
                                 sep != NULL ? "velo__psep" : "NULL",
                                 end != NULL ? "velo__pend" : "NULL"));
    cg->nopark_print_site = false;
    if (flush != NULL) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, print_flush_call(cg, file != NULL));
    }
    if (render_guard) {
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* Encode a channel payload node @p v (static type @p vt) into the raw int64
 * slot the channel stores: an int by value, a bool as 0/1, a float by its bit
 * pattern (a union member-pun — supported by every compiler Velo targets, and
 * the inverse of the memcpy reinterpret in chan.c), an enum by value, a
 * channel as its counted pointer (chan_payload_is_word / _is_counted). */
cx_node_t *
lower_chan_encode(cg_t *cg, uint16_t mod, cg_ctype_t vt,
                  const velo_ast_node_t *v)
{
    cx_node_t *seq = cx_seq(cg);
    if (vt == CT_FLOAT) {
        cx_push(cg, seq,
                cx_text(cg, "((union { double velo__cf; int64_t velo__cb; }){ "
                            ".velo__cf = ("));
        cx_push(cg, seq, lower_native_expr(cg, mod, v));
        cx_push(cg, seq, cx_text(cg, ") }).velo__cb"));
        return seq;
    }
    if (vt == CT_BOOL) {
        cx_push(cg, seq, cx_text(cg, "(("));
        cx_push(cg, seq, lower_native_expr(cg, mod, v));
        cx_push(cg, seq, cx_text(cg, ") ? (int64_t)1 : (int64_t)0)"));
        return seq;
    }
    if (chan_payload_is_counted(vt)) {
        cx_push(cg, seq, cx_text(cg, "(int64_t)(intptr_t)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, v));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "(int64_t)("));
    cx_push(cg, seq, lower_native_expr(cg, mod, v));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* Decode the raw int64 slot in C variable @p bitsvar back to a value of static
 * type @p rt (the inverse of emit_chan_encode) — for a recv-bind target. */
cx_node_t *
lower_chan_decode(cg_t *cg, cg_ctype_t rt, const char *bitsvar)
{
    if (rt == CT_FLOAT) {
        return cx_textf(cg,
                        "((union { int64_t velo__cb; double velo__cf; }){ "
                        ".velo__cb = "
                        "(%s) }).velo__cf",
                        bitsvar);
    }
    if (rt == CT_BOOL) {
        return cx_textf(cg, "((%s) != 0)", bitsvar);
    }
    if (chan_payload_is_counted(rt)) {
        return cx_textf(cg, "((struct velo_chan *)(intptr_t)(%s))", bitsvar);
    }
    return cx_text(cg, bitsvar);
}

/* CX_DELEGATE trampoline: a bare task name in a value position. */
void
cx_emit_task_closure(cg_t *cg, const cx_node_t *self)
{
    emit_task_closure_value(cg, self->ast, self->type);
}

/* CX_DELEGATE trampoline: a prefixed declaration name (text = the prefix). */
void
cx_emit_user_name_pfx(cg_t *cg, const cx_node_t *self)
{
    emit_user_name(cg, self->text, self->ast);
}

/* `<pfx><Owner>___S___<member>` — THE ONE MANGLER for a member of a user
 * type's scope (VELO_MANGLE_JOINT_MEMBER): a struct method's plain fn, an
 * enum's member constant, a generator method's step-family stem, a
 * protocol's dispatch helper. Spelling the join inline as owner-prefix + "_" +
 * name would be forgeable from source (a single `_`), so struct `A` method
 * `b` would BE your `task A_b` in C (the VM would answer, the C would not
 * compile). One function, one reserved joint: the collision is
 * unconstructible and there is no second copy to drift. The buffered twin
 * is member_cname_str (the __eq__ helper sites). */
cx_node_t *
cx_member_cname(cg_t *cg, const char *pfx, uint16_t mod,
                const velo_ast_node_t *owner, const char *name, uint32_t len)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, mod, owner, pfx, NULL, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_MEMBER));
    cx_push(cg, seq, cx_text_n(cg, name, len));
    return seq;
}

/* CX_DELEGATE trampoline: a struct's monomorphized C name (ast = the struct
 * decl, type = the resolved instantiation). */
void
cx_emit_struct_cname(cg_t *cg, const cx_node_t *self)
{
    emit_struct_cname(cg, self->ast, self->type);
}

/* CX_DELEGATE trampoline: a typed zero value (ast = the nominal decl). */
void
cx_emit_native_zero(cg_t *cg, const cx_node_t *self)
{
    emit_native_zero(cg, self->mod, (cg_ctype_t)self->ct, self->ast,
                     self->type);
}

/* CX_DELEGATE trampoline: a struct's fault-edge brace-initializer (ast = the
 * struct decl, type = its instantiation). */
void
cx_emit_struct_fault_init(cg_t *cg, const cx_node_t *self)
{
    emit_struct_fault_init(cg, self->mod, self->ast, self->type);
}

/* CX_DELEGATE trampoline: a struct's monomorphized constructor name.
 * Non-static: scheduler-scale Slice B's struct-RESULT read in
 * codegen_async_await.c (emit_await_complex_struct_result) names the arena
 * constructor through it too, mirroring cx_emit_copy_cname's reach. */
void
cx_emit_ctor_cname(cg_t *cg, const cx_node_t *self)
{
    emit_ctor_cname(cg, self->ast, self->type);
}

/* CX_DELEGATE trampoline: a struct's monomorphized deep-copy fn name
 * (ast = the struct decl, type = the resolved instantiation). Non-static: the
 * boundary CALL sites in codegen_async_spawn.c name the copy fn through it. */
void
cx_emit_copy_cname(cg_t *cg, const cx_node_t *self)
{
    emit_copy_cname(cg, self->ast, self->type);
}

/* CX_DELEGATE trampoline: an enum's C name (ast = the enum decl). */
void
cx_emit_enum_cname(cg_t *cg, const cx_node_t *self)
{
    emit_enum_cname(cg, self->ast);
}

/* CX_DELEGATE trampoline: an `@extern name=` C symbol (ast = the extern
 * decl; the meta is re-read at write time — same bytes, no copy). */
void
cx_emit_extern_lit(cg_t *cg, const cx_node_t *self)
{
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(self->ast, &ext, NULL) == VELO_SUCCESS) {
        emit_extern_lit(cg->out, ext.name, ext.name_len);
    }
}

/* Its free= twin (T-CAP a): the declared releaser's C symbol. Reached
 * only from the wrapper arm that already tested ext.free_fn != NULL. */
void
cx_emit_extern_free_lit(cg_t *cg, const cx_node_t *self)
{
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(self->ast, &ext, NULL) == VELO_SUCCESS &&
        ext.free_fn != NULL) {
        emit_extern_lit(cg->out, ext.free_fn, ext.free_fn_len);
    }
}
