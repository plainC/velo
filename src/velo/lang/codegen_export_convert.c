/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_export_convert.c
 * @brief C backend, `--emit-lib`: the mirrors and their converters.
 *
 * The plain-C mirrors of the structs, enums, lists and sums an export
 * signature reaches, and the in / out converters that deep-copy between the
 * host's values and the library arena.
 */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_export_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/meta.h"
#include "velo/lang/type.h"
#include "velo/types.h"

/* Is struct field @p f declared `bool`? field_ctype answers CT_INT for it —
 * the internal struct spells a bool field `int64_t` (the annotation is routed
 * through the `@extern` fixed-width table, where `bool` is a row) — so the
 * category cannot tell a bool from an int, and the in-converter must: a host
 * may write any int64 into the mirror's `int64_t`, and a velo bool that is
 * neither 0 nor 1 is a state the language cannot express (`f.on == True` and
 * `not f.on` both false — review measurement). Read from the annotation's
 * recorded type, the one place the distinction survives. */
bool
export_field_is_bool(const velo_ast_node_t *f)
{
    return f->a != NULL && f->a->rtype != NULL &&
           f->a->rtype->kind == VELO_LT_BOOL;
}

/* The MIRROR spelling of struct @p sdecl's field @p f, with its trailing
 * separator (`int64_t `, `struct <stem>_T *`): the field-level twin of
 * cx_export_mirror_type, over the same categories. A category the checker
 * admits but this cannot spell is the shared-predicate drift, reported. */
static cx_node_t *
cx_export_field_type(cg_t *cg, const velo_ast_node_t *sdecl,
                     const velo_ast_node_t *f)
{
    cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
    const velo_ast_node_t *fs = field_struct(cg, sdecl, NULL, f);
    switch (ft) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
        return cx_textf(cg, "%s ", ct_cname(ft));
    case CT_STRING:
        return cx_text(cg, "velo_export_str_t ");
    case CT_ENUM:
    case CT_STRUCT:
        if (fs == NULL) {
            break;
        }
        {
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, ft == CT_ENUM ? "enum " : "struct "));
            cx_push(cg, seq, cx_export_mirror_name(cg, fs));
            cx_push(cg, seq, cx_text(cg, ft == CT_ENUM ? " " : " *"));
            return seq;
        }
    case CT_LIST_I64: {
        /* A list FIELD is its mirror BY VALUE (`struct <stem>_List_<T> tags;`),
         * two words inline in the struct — defined in the header before any
         * struct that holds one (emit_export_mirrors). */
        export_elem_t e = export_list_elem(field_type(sdecl, NULL, f));
        if (e.ct == CT_OTHER) {
            break;
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_export_list_name(cg, &e));
        cx_push(cg, seq, cx_text(cg, " "));
        return seq;
    }
    case CT_SUM: {
        /* A SUM field (S4) is its tagged-union mirror BY VALUE (`struct
         * <stem>_X lhs;`), defined in the header before any struct that holds
         * one — it needs only the variants' forward declarations itself. */
        const velo_ast_node_t *sd =
            sum_decl_of_type(field_type(sdecl, NULL, f));
        if (sd == NULL) {
            break;
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, sd));
        cx_push(cg, seq, cx_text(cg, " "));
        return seq;
    }
    default:
        break;
    }
    cg_fail(cg, f, VELO_CG_UNSUPPORTED,
            "'@export' reaches a struct field the C boundary has no "
            "spelling for (the checker should have refused it)");
    return cx_text(cg, "void ");
}

/* The MIRROR of sum @p sumdecl, into the header (S4, DEC-X-6): the tag enum —
 * `<stem>_X_NONE = 0` then one member per variant in DECLARATION order, 1-based
 * — and the tagged union of variant-mirror POINTERS. Defined after every
 * struct's forward declaration (a pointer needs only the tag) and before any
 * list mirror or struct definition that holds a sum by value. */
static void
emit_export_mirror_sum(cg_t *cg, const velo_ast_node_t *sumdecl)
{
    emit_doc_comment(cg, sumdecl->doc, sumdecl->doc_len);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* The tag of a velo sum value: its variant's 1-based "
                        "declaration order; 0 is None. */\n"
                        "enum "));
    cx_push(cg, seq, cx_export_sum_tag_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, " {\n    "));
    cx_push(cg, seq, cx_export_sum_tag_const(cg, sumdecl, NULL));
    cx_push(cg, seq, cx_text(cg, " = 0, /* a None value: as.* is NULL */\n"));
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq,
                cx_export_sum_tag_const(cg, sumdecl, sumdecl->items.items[i]));
        cx_push(cg, seq,
                cx_textf(cg, " = %d%s\n", (int)i + 1,
                         i + 1 < sumdecl->items.count ? "," : ""));
    }
    cx_push(cg, seq,
            cx_text(cg, "};\n"
                        "/* `tag` says which `as.*` member holds the value; "
                        "a NULL payload is None whatever\n"
                        " * the tag says, a NONE tag is None whatever `as.*` "
                        "holds, and a tag outside the\n"
                        " * enum is VELO_ERROR_INVALID_ARGUMENT. */\n"
                        "struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, " {\n    enum "));
    cx_push(cg, seq, cx_export_sum_tag_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, " tag;\n    union {\n"));
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vs = export_sum_variant(cg, sumdecl, i);
        if (vs == NULL) {
            cg_fail(cg, sumdecl, VELO_CG_UNSUPPORTED,
                    "'@export' reaches a sum whose variant names no struct "
                    "(the checker should have refused it)");
            return;
        }
        cx_push(cg, seq, cx_text(cg, "        struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, vs));
        cx_push(cg, seq, cx_text(cg, " *"));
        cx_push(cg, seq, cx_ident(cg, v->text, v->text_len));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    } as;\n};\n\n"));
    cx_write(cg, seq);
}

/* The MIRROR of a list of @p e, into the header: `struct <stem>_List_<T> {
 * <elem> *items; int64_t len; };` (DEC-X-5). Defined after every struct's
 * forward declaration (a struct element is a pointer, so the tag suffices) and
 * before any struct definition (a list FIELD is by value, so the struct that
 * holds one needs the complete type). */
static void
emit_export_mirror_list(cg_t *cg, const export_elem_t *e)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "/* A velo List["));
    cx_push(cg, seq, cx_export_elem_tail(cg, e));
    cx_push(cg, seq,
            cx_text(cg, "]: `len` elements at `items`; {NULL, 0} is empty. "
                        "*/\n"));
    cx_push(cg, seq, cx_export_list_name(cg, e));
    cx_push(cg, seq, cx_text(cg, " {\n    "));
    cx_push(cg, seq, cx_export_elem_type(cg, e));
    cx_push(cg, seq, cx_text(cg, e->ct == CT_STRUCT ? "*items;" : " *items;"));
    if (e->ct == CT_STRUCT) {
        cx_push(cg, seq, cx_text(cg, " /* an element that is NULL is None */"));
    }
    cx_push(cg, seq, cx_text(cg, "\n    int64_t len;\n};\n\n"));
    cx_write(cg, seq);
}

/* The MIRROR of enum @p edecl, into the header: `enum <stem>_E { <stem>_E_M =
 * <v>, … };` — the same members and VALUES as the internal `enum velo_user_E`
 * (emit_native_enum_def), so the converters' casts between the two are
 * value-preserving by construction. Both enums are compiled by the same
 * compiler with the same flags (the host includes the header the unit was
 * compiled against), so their widths agree too (design §2.7). */
static void
emit_export_mirror_enum(cg_t *cg, const velo_ast_node_t *edecl)
{
    emit_doc_comment(cg, edecl->doc, edecl->doc_len);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "enum "));
    cx_push(cg, seq, cx_export_mirror_name(cg, edecl));
    cx_push(cg, seq, cx_text(cg, " {\n"));
    for (size_t i = 0; i < edecl->items.count; i++) {
        const velo_ast_node_t *m = edecl->items.items[i];
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq, cx_export_mirror_name(cg, edecl));
        cx_push(cg, seq,
                cx_textf(cg, "_%.*s = %d", (int)m->text_len, m->text,
                         (int)m->ival)); /* fits: wide enums are refused */
        cx_push(cg, seq,
                cx_text(cg, i + 1 < edecl->items.count ? ",\n" : "\n"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n\n"));
    cx_write(cg, seq);
}

/* The MIRROR of struct @p sdecl, into the header — the same walk over the same
 * fields as emit_native_struct_def_one, spelled for a host: velo field names
 * (a reserved C name, cg_ident_escape, gets cx_ident's suffix, and the header
 * SAYS so beside it — the one place a host-visible name differs from the velo
 * one), mirror field types, `@align[N]` carried on member 0 as
 * VELO_EXPORT_ALIGNAS (cgexport.h:
 * `_Alignas` in C, `alignas` in C++) so a host that allocates one gets the
 * alignment the velo type promises. A field-less struct gets the same
 * placeholder member the internal definition has: ISO C needs one. */
static void
emit_export_mirror_struct(cg_t *cg, const velo_ast_node_t *sdecl)
{
    emit_doc_comment(cg, sdecl->doc, sdecl->doc_len);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, " {\n"));
    const uint32_t want_align = struct_requested_align(sdecl);
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
        cx_push(cg, seq, cx_text(cg, "    "));
        if (i == 0 && want_align != 0) {
            cx_push(cg, seq,
                    cx_textf(cg, "VELO_EXPORT_ALIGNAS(%u) ", want_align));
        }
        cx_push(cg, seq, cx_export_field_type(cg, sdecl, f));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
        cx_push(cg, seq, cx_text(cg, ";"));
        if (ft == CT_STRUCT) {
            cx_push(cg, seq, cx_text(cg, " /* NULL = None */"));
        }
        if (export_field_is_bool(f)) {
            /* The mirror says int64_t (the unit's own representation of a
             * bool field); the host is told what the unit will make of it. */
            cx_push(cg, seq, cx_text(cg, " /* a velo bool: 0 or 1 */"));
        }
        if (*cg_ident_escape(cg, f->text, f->text_len) != '\0') {
            cx_push(cg, seq,
                    cx_textf(cg,
                             " /* the velo field `%.*s` (a reserved C name) */",
                             (int)f->text_len, f->text));
        }
        cx_push(cg, seq, cx_text(cg, "\n"));
    }
    if (sdecl->items.count == 0) {
        cx_push(cg, seq, cx_text(cg, "    "));
        if (want_align != 0) {
            cx_push(cg, seq,
                    cx_textf(cg, "VELO_EXPORT_ALIGNAS(%u) ", want_align));
        }
        cx_push(cg, seq,
                cx_text(cg, "char velo__unit; /* no fields: ISO C needs a "
                            "member */\n"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n\n"));
    cx_write(cg, seq);
}

/* The mirrors section of the header: every enum, then a forward declaration of
 * every struct (so a field may point at a struct declared later, and the
 * host's compiler never sees a tag for the first time inside another struct),
 * then every struct — each in program declaration order. */
void
emit_export_mirrors(cg_t *cg, const export_types_t *et)
{
    cx_node_t *lead = cx_seq(cg);
    cx_push(cg, lead,
            cx_text(cg,
                    "/* THE C MIRRORS of the velo types this library's exports "
                    "take or return:\n"
                    " * independent plain-C "
                    "spellings generated from the\n"
                    " * same declarations as the unit's internal structs. A "
                    "struct crosses as a\n"
                    " * POINTER (NULL = None): borrowed and deep-copied when "
                    "passed, deep-copied into\n"
                    " * your arena when returned (sharing and cycles "
                    "preserved both ways). A str\n"
                    " * or bytes field is a velo_export_str_t; an enum field "
                    "is its mirror enum. Use\n"
                    " * DESIGNATED initialisers: a field added to the velo "
                    "struct is appended here.\n"
                    " * An enum ordinal outside the declaration, or a "
                    "malformed string field, is\n"
                    " * refused with VELO_ERROR_INVALID_ARGUMENT. A List[T] "
                    "is a `struct <stem>_List_<T>\n"
                    " * {items, len}` BY VALUE: `len` is "
                    "authoritative on input and\n"
                    " * `items` may be NULL only with len 0 (else "
                    "VELO_ERROR_INVALID_ARGUMENT); on output\n"
                    " * `items` lives in your arena; {NULL, 0} is the empty "
                    "list, and a struct element\n"
                    " * that is NULL is None. LIMITS: the struct copy is "
                    "recursive C — one frame per\n"
                    " * level of struct NESTING (two per level nested through "
                    "a list field), so a\n"
                    " * chain some hundred thousand structs deep can overflow "
                    "the stack; a list's\n"
                    " * LENGTH adds no depth (its elements are walked "
                    "iteratively) — and the identity\n"
                    " * map is hashed (a crossing is O(n) in nodes). */\n\n"));
    if (export_types_any_sum(cg, et)) {
        /* The SUM sentences (S4), only when a sum is reached — a sum-free
         * header reads exactly as S3's. */
        cx_push(cg, lead,
                cx_text(cg,
                        "/* A velo SUM `type X = A | B` crosses BY VALUE as "
                        "`struct <stem>_X { tag; union\n"
                        " * { struct <stem>_A *A; ... } as; }`: "
                        "`tag` is the variant's 1-based\n"
                        " * order in the declaration (the `enum <stem>_X_tag` "
                        "beside it), 0 = None. A\n"
                        " * zero-initialised sum is None; a NULL payload under "
                        "any tag is None, as is a NONE\n"
                        " * tag over any payload; a tag the\n"
                        " * enum does not have is VELO_ERROR_INVALID_ARGUMENT. "
                        "The payload struct is\n"
                        " * identity-mapped like any other struct, so sharing "
                        "and cycles through a sum\n"
                        " * cross intact; a List[X] is an array of the "
                        "by-value mirror. */\n\n"));
    }
    cx_write(cg, lead);
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_ENUM_DECL) {
            emit_export_mirror_enum(cg, d);
        }
    }
    cx_node_t *fwd = cx_seq(cg);
    bool any = false;
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_STRUCT_DECL) {
            cx_push(cg, fwd, cx_text(cg, "struct "));
            cx_push(cg, fwd, cx_export_mirror_name(cg, d));
            cx_push(cg, fwd, cx_text(cg, ";\n"));
            any = true;
        }
    }
    if (any) {
        cx_push(cg, fwd, cx_text(cg, "\n"));
    }
    cx_write(cg, fwd);
    for (size_t i = 0; i < et->count && !cg->failed; i++) {
        /* The SUMS (S4): after the forward declarations they point at, before
         * any list mirror or struct definition that holds one by value. */
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_SUM_DECL) {
            emit_export_mirror_sum(cg, d);
        }
    }
    for (size_t i = 0; i < et->nlists; i++) {
        emit_export_mirror_list(cg, &et->lists[i].elem);
    }
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_STRUCT_DECL) {
            emit_export_mirror_struct(cg, d);
        }
    }
}

/* The INPUT VALIDATOR of enum @p edecl, into the unit: E's `enum_ok` helper
 * (cx_export_helper_name), `static bool ...(int64_t)` — true iff the ordinal is
 * one of the declared members, or for a `@flags` enum any subset of the
 * declared bits. An ordinal a host made up is a named fault at the boundary
 * (cgexport.h rule 5), never a value the body's `match` was not written for. An
 * `==` chain rather than a `switch`: two members of a non-`@unique` enum may
 * share a value, and duplicate `case` labels do not compile. */
static void
emit_export_enum_validator(cg_t *cg, const velo_ast_node_t *edecl)
{
    uint32_t mask = 0;
    bool flags =
        velo_lang_meta_enum_derives(edecl, &mask, NULL) == VELO_SUCCESS &&
        (mask & VELO_LANG_META_ENUM_FLAGS) != 0;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static bool\n"));
    cx_push(cg, seq, cx_export_helper_name(cg, "enum_ok", edecl));
    cx_push(cg, seq, cx_text(cg, "(int64_t velo__v)\n{\n    return "));
    if (flags) {
        cx_push(cg, seq, cx_text(cg, "(velo__v & ~(int64_t)(0"));
        for (size_t i = 0; i < edecl->items.count; i++) {
            cx_push(cg, seq,
                    cx_textf(cg, " | %d", (int)edecl->items.items[i]->ival));
        }
        cx_push(cg, seq, cx_text(cg, ")) == 0;\n}\n\n"));
    } else {
        if (edecl->items.count == 0) {
            cx_push(cg, seq, cx_text(cg, "false"));
        }
        for (size_t i = 0; i < edecl->items.count; i++) {
            cx_push(cg, seq,
                    cx_textf(cg, "%svelo__v == %d", i > 0 ? " || " : "",
                             (int)edecl->items.items[i]->ival));
        }
        cx_push(cg, seq, cx_text(cg, ";\n}\n\n"));
    }
    cx_write(cg, seq);
}

/* The shared IN-COPY of a str/bytes FIELD, into the unit: validates the two
 * malformed shapes cgexport.h names (a negative `len`; `bytes == NULL` with
 * `len != 0`) into @p velo__err and deep-copies the rest into the library
 * arena through velo_cgstr_dup — a fresh header AND a fresh NUL-terminated
 * buffer, so the body never holds a pointer into host memory. A legal
 * `{NULL, 0}` is the empty string. The top-level string PARAMETER keeps its
 * own inline spelling in emit_export_wrapper (S1's, pinned byte-for-byte);
 * this is the field form, where a function is the only way to validate inside
 * a converter without an early return that would skip the sibling fields. */
static void
emit_export_in_str(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static velo_cgstr *\n"));
    cx_push(cg, seq, cx_export_in_str_name(cg));
    cx_push(cg, seq,
            cx_text(cg, "(velo_arena_t *velo__arena, velo_export_str_t "
                        "velo__s,\n"
                        "           velo_error_code_t *velo__err)\n{\n"
                        "    if (velo__s.len < 0 || (velo__s.bytes == NULL && "
                        "velo__s.len != 0)) {\n"
                        "        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    velo_cgstr velo__v = {velo__s.bytes != NULL ? "
                        "velo__s.bytes : \"\", velo__s.len};\n"
                        "    return velo_cgstr_dup(velo__arena, &velo__v);\n"
                        "}\n\n"));
    cx_write(cg, seq);
}

/* The signature of struct @p sdecl's converter in direction @p dir, without
 * the trailing `;` / body, named by cx_export_helper_name (`in` / `out`):
 * `static <to> *<in>(velo_arena_t *, const struct <stem>_S *,
 * velo_cgdict_ii *, velo_error_code_t *)` / `static struct <stem>_S
 * *<out>(velo_export_arena_t *, velo_arena_t *, const struct velo_user_S *,
 * velo_cgdict_ii *, velo_error_code_t *)`.
 * @p named writes the parameter names (a definition); unnamed is the forward
 * declaration every converter gets first, so mutually-referencing structs'
 * converters can call each other. */
static cx_node_t *
cx_export_converter_sig(cg_t *cg, const velo_ast_node_t *sdecl, uint8_t dir,
                        bool named)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static "));
    if (dir == EXPORT_DIR_IN) {
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, sdecl->mod_id, sdecl,
                             NULL, NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, named ? " *\n" : " *"));
        cx_push(cg, seq, cx_export_helper_name(cg, "in", sdecl));
        cx_push(cg, seq,
                cx_text(cg, named ? "(velo_arena_t *velo__arena, const struct "
                                  : "(velo_arena_t *, const struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
        cx_push(cg, seq,
                cx_text(cg, named ? " *velo__src,\n"
                                    "    velo_cgptrmap *velo__seen, "
                                    "velo_error_code_t *velo__err)"
                                  : " *, velo_cgptrmap *, "
                                    "velo_error_code_t *)"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, named ? " *\n" : " *"));
    cx_push(cg, seq, cx_export_helper_name(cg, "out", sdecl));
    cx_push(cg, seq,
            cx_text(cg, named ? "(velo_export_arena_t *velo__out, "
                                "velo_arena_t *velo__arena,\n"
                                "    const struct "
                              : "(velo_export_arena_t *, velo_arena_t *, "
                                "const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, sdecl->mod_id, sdecl, NULL,
                         NULL, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, named ? " *velo__src, velo_cgptrmap *velo__seen,\n"
                                "    velo_error_code_t *velo__err)"
                              : " *, velo_cgptrmap *, velo_error_code_t *)"));
    return seq;
}

/* The map-threaded PROLOGUE shared by both converters: NULL in → NULL out (a
 * None); then STOP if the status is already latched — an earlier OOM (the
 * node allocations may keep succeeding while the map's table cannot grow: a
 * failed velo_cgptrmap_set growth latches and records nothing, so a node would
 * never be recorded, a back-edge would miss, and a cyclic graph would recurse
 * until the host's stack overflowed — review finding) or a refused field; the
 * wrapper never runs the body or keeps the out-copy once the status is
 * non-success, so nothing is lost by returning early. Then the src->copy
 * lookup (keyed on the SOURCE pointer, matching
 * velo_cguser_<S>___I___copy[___I___rec]'s id()), returning the copy already
 * made when the node was reached before; then the allocation of the copy
 * `velo__o` of type @p otype into @p arena and its registration BEFORE any
 * field is copied, so a back-edge finds the in-progress copy and a cycle
 * terminates. The map is the HASHED velo_cgptrmap (S2's velo_cgdict_ii was a
 * linear scan, O(n^2) over a crossing) and grows in the LIBRARY arena
 * (`velo__arena`) in both directions — rewound at the call's end, so an
 * out-copy leaves nothing but the result in the caller's arena. */
static void
cx_export_converter_prologue(cg_t *cg, cx_node_t *seq, cx_node_t *otype,
                             const velo_ast_node_t *sdecl, const char *arena)
{
    cx_push(cg, seq,
            cx_text(cg, "{\n"
                        "    if (velo__src == NULL || *velo__err != "
                        "VELO_SUCCESS) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    void *velo__hit = velo_cgptrmap_find(velo__seen, "
                        "velo__src);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return ("));
    cx_push(cg, seq, otype);
    cx_push(cg, seq,
            cx_text(cg, " *)velo__hit;\n"
                        "    }\n"
                        "    "));
    cx_push(cg, seq, otype);
    cx_push(cg, seq, cx_struct_alloc(cg, sdecl, arena));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgptrmap_set(velo__arena, velo__seen, "
                        "velo__src, velo__o);\n"));
}

/* The IN-converter of struct @p sdecl, into the unit: mirror → internal, into
 * the library arena, map-threaded (see the section comment). Field by field,
 * BY NAME: a scalar is assigned; an enum is validated through its
 * `enum_ok` helper (a bad ordinal latches INVALID_ARGUMENT — the rest of
 * this node is still assigned, the next node's prologue stops, and the body is
 * skipped by the wrapper's guard) and cast to the internal enum; a str/bytes
 * goes through the `in_str` helper; a struct recurses with the same map. */
static void
emit_export_in_converter(cg_t *cg, const velo_ast_node_t *sdecl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_export_converter_sig(cg, sdecl, EXPORT_DIR_IN, true));
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_node_t *otype = cx_seq(cg);
    cx_push(cg, otype, cx_text(cg, "struct "));
    cx_push(cg, otype,
            cx_delegate2(cg, cx_emit_struct_cname, sdecl->mod_id, sdecl, NULL,
                         NULL, 0, NULL));
    cx_export_converter_prologue(cg, seq, otype, sdecl, "velo__arena");
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
        const velo_ast_node_t *fs = field_struct(cg, sdecl, NULL, f);
        cx_node_t *id = cx_ident(cg, f->text, f->text_len);
        if (ft == CT_ENUM && fs != NULL) {
            cx_push(cg, seq, cx_text(cg, "    if (!"));
            cx_push(cg, seq, cx_export_helper_name(cg, "enum_ok", fs));
            cx_push(cg, seq, cx_text(cg, "((int64_t)velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq,
                    cx_text(cg, ")) {\n"
                                "        *velo__err = "
                                "VELO_ERROR_INVALID_ARGUMENT;\n"
                                "    }\n"));
        }
        cx_push(cg, seq, cx_text(cg, "    velo__o->"));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, " = "));
        switch (ft) {
        case CT_STRING:
            cx_push(cg, seq, cx_export_in_str_name(cg));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", velo__err);\n"));
            break;
        case CT_ENUM:
            cx_push(cg, seq, cx_text(cg, "(enum "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_enum_cname, 0, fs, NULL, NULL, 0,
                                 NULL));
            cx_push(cg, seq, cx_text(cg, ")velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ";\n"));
            break;
        case CT_STRUCT:
            cx_push(cg, seq, cx_export_helper_name(cg, "in", fs));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", velo__seen, velo__err);\n"));
            break;
        case CT_SUM: {
            /* A sum field (S4): its in-converter, the SAME map — the payload
             * struct behind the sum is one object however it is reached. */
            const velo_ast_node_t *sd =
                sum_decl_of_type(field_type(sdecl, NULL, f));
            if (sd == NULL) {
                cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                        "'@export' reaches a sum field the C boundary has no "
                        "spelling for (the checker should have refused it)");
                break;
            }
            cx_push(cg, seq, cx_export_helper_name(cg, "in", sd));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", velo__seen, velo__err);\n"));
            break;
        }
        case CT_LIST_I64: {
            /* A list field: its in-converter (S3), handed the SAME map when
             * its elements are structs (or sums, S4) so a struct shared
             * between a field and a list slot stays one object. */
            export_elem_t e = export_list_elem(field_type(sdecl, NULL, f));
            if (e.ct == CT_OTHER) {
                cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                        "'@export' reaches a List field whose element the C "
                        "boundary has no spelling for (the checker should "
                        "have refused it)");
                break;
            }
            cx_push(cg, seq, cx_export_list_helper_name(cg, "in", &e));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq,
                    cx_text(cg, export_elem_mapped(&e)
                                    ? ", velo__seen, velo__err);\n"
                                    : ", velo__err);\n"));
            break;
        }
        default:
            cx_push(cg, seq, cx_text(cg, "velo__src->"));
            cx_push(cg, seq, id);
            /* A bool field is NORMALISED, not trusted: the host's int64 is
             * folded to 0/1 so the body sees a velo bool (review finding —
             * `.on = 2` made a value that was neither True nor False). */
            cx_push(cg, seq,
                    cx_text(cg, export_field_is_bool(f) ? " != 0;\n" : ";\n"));
            break;
        }
    }
    if (sdecl->items.count == 0) {
        cx_push(cg, seq, cx_text(cg, "    velo__o->velo__unit = 0;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
}

/* The OUT-converter of struct @p sdecl, into the unit: internal → mirror, into
 * the CALLER's arena (`velo__out`), map-threaded with the map in the library
 * arena (see the section comment). A str/bytes field is velo_export_str_copy
 * (NUL-terminated, a velo None string crossing as `{"", 0}` — the same rule as
 * a string return); its false — an OOM in the caller's arena — latches
 * VELO_ERROR_OUT_OF_MEMORY, and the wrapper rewinds. The struct allocation
 * itself goes through velo_cgalloc, latched the same way by the wrapper's
 * out-copy binding. */
static void
emit_export_out_converter(cg_t *cg, const velo_ast_node_t *sdecl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_export_converter_sig(cg, sdecl, EXPORT_DIR_OUT, true));
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_node_t *otype = cx_seq(cg);
    cx_push(cg, otype, cx_text(cg, "struct "));
    cx_push(cg, otype, cx_export_mirror_name(cg, sdecl));
    cx_export_converter_prologue(cg, seq, otype, sdecl,
                                 "&velo__out->velo__arena");
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
        const velo_ast_node_t *fs = field_struct(cg, sdecl, NULL, f);
        cx_node_t *id = cx_ident(cg, f->text, f->text_len);
        if (ft == CT_STRING) {
            cx_push(cg, seq,
                    cx_text(cg, "    if (!velo_export_str_copy(\n"
                                "            velo__out, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, " != NULL ? velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq,
                    cx_text(cg, "->velo__bytes : \"\",\n"
                                "            velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, " != NULL ? velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, "->velo__len : 0, &velo__o->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq,
                    cx_text(cg, ")) {\n"
                                "        *velo__err = "
                                "VELO_ERROR_OUT_OF_MEMORY;\n"
                                "    }\n"));
            continue;
        }
        cx_push(cg, seq, cx_text(cg, "    velo__o->"));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, " = "));
        switch (ft) {
        case CT_ENUM:
            cx_push(cg, seq, cx_text(cg, "(enum "));
            cx_push(cg, seq, cx_export_mirror_name(cg, fs));
            cx_push(cg, seq, cx_text(cg, ")velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ";\n"));
            break;
        case CT_STRUCT:
            cx_push(cg, seq, cx_export_helper_name(cg, "out", fs));
            cx_push(cg, seq,
                    cx_text(cg, "(velo__out, velo__arena, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", velo__seen, velo__err);\n"));
            break;
        case CT_SUM: {
            /* A sum field (S4): its out-converter, the SAME map. */
            const velo_ast_node_t *sd =
                sum_decl_of_type(field_type(sdecl, NULL, f));
            if (sd == NULL) {
                cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                        "'@export' reaches a sum field the C boundary has no "
                        "spelling for (the checker should have refused it)");
                break;
            }
            cx_push(cg, seq, cx_export_helper_name(cg, "out", sd));
            cx_push(cg, seq,
                    cx_text(cg, "(velo__out, velo__arena, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", velo__seen, velo__err);\n"));
            break;
        }
        case CT_LIST_I64: {
            export_elem_t e = export_list_elem(field_type(sdecl, NULL, f));
            if (e.ct == CT_OTHER) {
                cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                        "'@export' reaches a List field whose element the C "
                        "boundary has no spelling for (the checker should "
                        "have refused it)");
                break;
            }
            cx_push(cg, seq, cx_export_list_helper_name(cg, "out", &e));
            cx_push(cg, seq,
                    cx_text(cg, export_elem_mapped(&e)
                                    ? "(velo__out, velo__arena, velo__src->"
                                    : "(velo__out, velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq,
                    cx_text(cg, export_elem_mapped(&e)
                                    ? ", velo__seen, velo__err);\n"
                                    : ", velo__err);\n"));
            break;
        }
        default:
            cx_push(cg, seq, cx_text(cg, "velo__src->"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ";\n"));
            break;
        }
    }
    if (sdecl->items.count == 0) {
        cx_push(cg, seq, cx_text(cg, "    velo__o->velo__unit = 0;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
}

/* The signature of the LIST converter for element @p e in direction @p dir,
 * without the trailing `;` / body, named by cx_export_list_helper_name:
 *   IN   `static velo_list_i64 *<in>(velo_arena_t *,
 *         struct <stem>_List_<T>, [velo_cgptrmap *,] velo_error_code_t *)`
 *   OUT  `static struct <stem>_List_<T> <out>(
 *         velo_export_arena_t *, [velo_arena_t *,] const velo_list_i64 *,
 *         [velo_cgptrmap *,] velo_error_code_t *)`
 * The MAP (and, on the way out, the library arena it grows in) is a parameter
 * only for a STRUCT or SUM element (export_elem_mapped): nothing else is
 * identity-mapped, and an unused parameter is a warning in a host's `-Wextra`
 * build. The mirror is taken and returned BY VALUE (two words), the internal
 * list by pointer. */
static cx_node_t *
cx_export_list_converter_sig(cg_t *cg, const export_elem_t *e, uint8_t dir,
                             bool named)
{
    bool mapped = export_elem_mapped(e);
    cx_node_t *seq = cx_seq(cg);
    if (dir == EXPORT_DIR_IN) {
        cx_push(cg, seq,
                cx_text(cg, named ? "static velo_list_i64 *\n"
                                  : "static velo_list_i64 *"));
        cx_push(cg, seq, cx_export_list_helper_name(cg, "in", e));
        cx_push(cg, seq,
                cx_text(cg, named ? "(velo_arena_t *velo__arena, "
                                  : "(velo_arena_t *, "));
        cx_push(cg, seq, cx_export_list_name(cg, e));
        if (named) {
            cx_push(cg, seq,
                    cx_text(cg, mapped ? " velo__src,\n"
                                         "    velo_cgptrmap *velo__seen, "
                                         "velo_error_code_t *velo__err)"
                                       : " velo__src,\n"
                                         "    velo_error_code_t *velo__err)"));
        } else {
            cx_push(cg, seq,
                    cx_text(cg, mapped ? ", velo_cgptrmap *, "
                                         "velo_error_code_t *)"
                                       : ", velo_error_code_t *)"));
        }
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "static "));
    cx_push(cg, seq, cx_export_list_name(cg, e));
    cx_push(cg, seq, cx_text(cg, named ? "\n" : " "));
    cx_push(cg, seq, cx_export_list_helper_name(cg, "out", e));
    if (named) {
        cx_push(cg, seq,
                cx_text(cg, mapped ? "(velo_export_arena_t *velo__out, "
                                     "velo_arena_t *velo__arena,\n"
                                     "    const velo_list_i64 *velo__src, "
                                     "velo_cgptrmap *velo__seen,\n"
                                     "    velo_error_code_t *velo__err)"
                                   : "(velo_export_arena_t *velo__out, "
                                     "const velo_list_i64 *velo__src,\n"
                                     "    velo_error_code_t *velo__err)"));
    } else {
        cx_push(cg, seq,
                cx_text(cg, mapped ? "(velo_export_arena_t *, velo_arena_t *, "
                                     "const velo_list_i64 *, velo_cgptrmap *, "
                                     "velo_error_code_t *)"
                                   : "(velo_export_arena_t *, const "
                                     "velo_list_i64 *, velo_error_code_t *)"));
    }
    return seq;
}

/* The IN-converter of a list of @p e, into the unit: mirror → internal, into
 * the library arena, ITERATIVE over the elements. It refuses the two
 * malformed shapes a host can write (`len < 0`; `items == NULL` with `len !=
 * 0` — cgexport.h rule 5, the list twin of the string rule) by latching
 * INVALID_ARGUMENT, then mints the internal list at its final length
 * (velo_cglist_i64_blank) and fills slot by slot: an int as is, a float
 * bit-punned into its slot, a bool normalised to 0/1, a str/bytes through
 * the `in_str` helper (validated and deep-copied), an enum validated through
 * its `enum_ok` helper, a struct through its in-converter with the SHARED map.
 * The loop stops at the first latched status: the body never runs on a
 * partial list (the wrapper's guard), so nothing is lost. */
static void
emit_export_in_list_converter(cg_t *cg, const export_elem_t *e)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_export_list_converter_sig(cg, e, EXPORT_DIR_IN, true));
    cx_push(cg, seq,
            cx_text(cg, "\n{\n"
                        "    if (*velo__err != VELO_SUCCESS) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    if (velo__src.len < 0 || (velo__src.items == NULL "
                        "&& velo__src.len != 0)) {\n"
                        "        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    velo_list_i64 *velo__o = "
                        "velo_cglist_i64_blank(velo__arena, velo__src.len);\n"
                        "    if (*velo__err != VELO_SUCCESS) {\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    for (int64_t velo__k = 0; velo__k < velo__src.len "
                        "&& *velo__err == VELO_SUCCESS;\n"
                        "         velo__k++) {\n"));
    switch (e->ct) {
    case CT_ENUM:
        cx_push(cg, seq, cx_text(cg, "        if (!"));
        cx_push(cg, seq, cx_export_helper_name(cg, "enum_ok", e->decl));
        cx_push(cg, seq,
                cx_text(cg, "((int64_t)velo__src.items[velo__k])) {\n"
                            "            *velo__err = "
                            "VELO_ERROR_INVALID_ARGUMENT;\n"
                            "        }\n"
                            "        velo__o->velo__items[velo__k] = "
                            "(int64_t)velo__src.items[velo__k];\n"));
        break;
    case CT_FLOAT:
        cx_push(cg, seq,
                cx_text(cg,
                        "        velo__o->velo__items[velo__k] = "
                        "velo_cg_f64_to_slot(velo__src.items[velo__k]);\n"));
        break;
    case CT_BOOL:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o->velo__items[velo__k] = "
                            "velo__src.items[velo__k] ? 1 : 0;\n"));
        break;
    case CT_STRING:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o->velo__items[velo__k] = "
                            "(int64_t)(uintptr_t)"));
        cx_push(cg, seq, cx_export_in_str_name(cg));
        cx_push(cg, seq,
                cx_text(cg, "(\n            velo__arena, "
                            "velo__src.items[velo__k], velo__err);\n"));
        break;
    case CT_STRUCT:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o->velo__items[velo__k] = "
                            "(int64_t)(uintptr_t)"));
        cx_push(cg, seq, cx_export_helper_name(cg, "in", e->decl));
        cx_push(cg, seq,
                cx_text(cg, "(\n            velo__arena, "
                            "velo__src.items[velo__k], velo__seen, "
                            "velo__err);\n"));
        break;
    case CT_SUM:
        /* A sum element (S4): the by-value pair through the sum's
         * in-converter, then re-minted into an arena CELL — the slot holds a
         * pointer to it (ct_slot_cell), never the pair itself. A NULL cell
         * (an OOM latch) reads back as None through velo_cgproto_slot_get. */
        cx_push(cg, seq,
                cx_text(cg, "        velo__o->velo__items[velo__k] = "
                            "(int64_t)(uintptr_t)velo_cgproto_cell(\n"
                            "            velo__arena, "));
        cx_push(cg, seq, cx_export_helper_name(cg, "in", e->decl));
        cx_push(cg, seq,
                cx_text(cg, "(velo__arena, velo__src.items[velo__k],\n"
                            "                                    velo__seen, "
                            "velo__err));\n"));
        break;
    default:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o->velo__items[velo__k] = "
                            "velo__src.items[velo__k];\n"));
        break;
    }
    cx_push(cg, seq, cx_text(cg, "    }\n    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
}

/* The OUT-converter of a list of @p e, into the unit: internal → mirror, the
 * `items` array in the CALLER's arena, ITERATIVE over the elements. An empty
 * (or NULL — the backend has no None list, but the zero is the same) source is
 * `{NULL, 0}`; otherwise the array is minted through velo_cgalloc under the
 * wrapper's out-copy latch and filled slot by slot — a float un-punned, a bool
 * read as 0/1, a str/bytes through velo_export_str_copy (NUL-terminated, a
 * velo None string as `{"", 0}`), an enum cast to its mirror, a struct
 * through its out-converter with the SHARED map. Any OOM latches, the loop
 * stops, and the wrapper rewinds the caller's arena and returns the zero. */
static void
emit_export_out_list_converter(cg_t *cg, const export_elem_t *e)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_export_list_converter_sig(cg, e, EXPORT_DIR_OUT, true));
    cx_push(cg, seq, cx_text(cg, "\n{\n    "));
    cx_push(cg, seq, cx_export_list_name(cg, e));
    cx_push(cg, seq, cx_text(cg, " velo__o = {("));
    cx_push(cg, seq, cx_export_elem_type(cg, e));
    cx_push(cg, seq,
            cx_text(cg, e->ct == CT_STRUCT ? "*)0, 0};\n" : " *)0, 0};\n"));
    cx_push(cg, seq,
            cx_text(cg, "    if (velo__src == NULL || velo__src->velo__len "
                        "<= 0 || *velo__err != VELO_SUCCESS) {\n"
                        "        return velo__o;\n"
                        "    }\n"
                        "    if ((uint64_t)velo__src->velo__len > SIZE_MAX / "
                        "sizeof *velo__o.items) {\n"
                        "        *velo__err = VELO_ERROR_OUT_OF_MEMORY;\n"
                        "        return velo__o;\n"
                        "    }\n"
                        "    velo__o.items = velo_cgalloc(&velo__out->"
                        "velo__arena,\n"
                        "                                 (size_t)velo__src->"
                        "velo__len * sizeof *velo__o.items);\n"
                        "    if (velo__o.items == NULL) {\n"
                        "        return velo__o;\n"
                        "    }\n"
                        "    velo__o.len = velo__src->velo__len;\n"
                        "    for (int64_t velo__k = 0; velo__k < velo__o.len "
                        "&& *velo__err == VELO_SUCCESS;\n"
                        "         velo__k++) {\n"));
    switch (e->ct) {
    case CT_FLOAT:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o.items[velo__k] = "
                            "velo_cg_slot_to_f64(velo__src->"
                            "velo__items[velo__k]);\n"));
        break;
    case CT_BOOL:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o.items[velo__k] = "
                            "velo__src->velo__items[velo__k] != 0;\n"));
        break;
    case CT_STRING:
        cx_push(cg, seq,
                cx_text(cg, "        velo_cgstr *velo__e = (velo_cgstr *)"
                            "(uintptr_t)velo__src->velo__items[velo__k];\n"
                            "        if (!velo_export_str_copy(\n"
                            "                velo__out, velo__e != NULL ? "
                            "velo__e->velo__bytes : \"\",\n"
                            "                velo__e != NULL ? "
                            "velo__e->velo__len : 0, "
                            "&velo__o.items[velo__k])) {\n"
                            "            *velo__err = "
                            "VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        }\n"));
        break;
    case CT_ENUM:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o.items[velo__k] = (enum "));
        cx_push(cg, seq, cx_export_mirror_name(cg, e->decl));
        cx_push(cg, seq, cx_text(cg, ")velo__src->velo__items[velo__k];\n"));
        break;
    case CT_STRUCT:
        cx_push(cg, seq, cx_text(cg, "        velo__o.items[velo__k] = "));
        cx_push(cg, seq, cx_export_helper_name(cg, "out", e->decl));
        cx_push(cg, seq,
                cx_text(cg, "(\n            velo__out, velo__arena,\n"
                            "            (const struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, e->decl->mod_id, e->decl,
                             NULL, NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, " *)(uintptr_t)velo__src->velo__items[velo__k],\n"
                            "            velo__seen, velo__err);\n"));
        break;
    case CT_SUM:
        /* A sum element (S4): the slot's CELL dereferenced (a 0 slot — an
         * OOM-latched cell — reads as None), the pair through the sum's
         * out-converter into the by-value mirror slot. */
        cx_push(cg, seq, cx_text(cg, "        velo__o.items[velo__k] = "));
        cx_push(cg, seq, cx_export_helper_name(cg, "out", e->decl));
        cx_push(cg, seq,
                cx_text(cg, "(\n            velo__out, velo__arena,\n"
                            "            velo_cgproto_slot_get(velo__src->"
                            "velo__items[velo__k]), velo__seen,\n"
                            "            velo__err);\n"));
        break;
    default:
        cx_push(cg, seq,
                cx_text(cg, "        velo__o.items[velo__k] = "
                            "velo__src->velo__items[velo__k];\n"));
        break;
    }
    cx_push(cg, seq, cx_text(cg, "    }\n    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
}

/* The signature of sum @p sumdecl's converter in direction @p dir (S4),
 * without the trailing `;` / body, named by cx_export_helper_name (`in` /
 * `out`; the sum's tail is its own, unique among the mirrors):
 *   IN   `static velo_cgproto <in>(velo_arena_t *, struct <stem>_X,
 *         velo_cgptrmap *, velo_error_code_t *)`
 *   OUT  `static struct <stem>_X <out>(velo_export_arena_t *,
 *         velo_arena_t *, velo_cgproto, velo_cgptrmap *, velo_error_code_t *)`
 * Both take the MAP: the payload struct behind the sum is identity-mapped
 * through its own converter. */
static cx_node_t *
cx_export_sum_converter_sig(cg_t *cg, const velo_ast_node_t *sumdecl,
                            uint8_t dir, bool named)
{
    cx_node_t *seq = cx_seq(cg);
    if (dir == EXPORT_DIR_IN) {
        cx_push(cg, seq,
                cx_text(cg, named ? "static velo_cgproto\n"
                                  : "static velo_cgproto "));
        cx_push(cg, seq, cx_export_helper_name(cg, "in", sumdecl));
        cx_push(cg, seq,
                cx_text(cg, named ? "(velo_arena_t *velo__arena, struct "
                                  : "(velo_arena_t *, struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, sumdecl));
        cx_push(cg, seq,
                cx_text(cg, named ? " velo__src,\n"
                                    "    velo_cgptrmap *velo__seen, "
                                    "velo_error_code_t *velo__err)"
                                  : ", velo_cgptrmap *, "
                                    "velo_error_code_t *)"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, named ? "\n" : " "));
    cx_push(cg, seq, cx_export_helper_name(cg, "out", sumdecl));
    cx_push(cg, seq,
            cx_text(cg, named ? "(velo_export_arena_t *velo__out, "
                                "velo_arena_t *velo__arena,\n"
                                "    velo_cgproto velo__src, velo_cgptrmap "
                                "*velo__seen,\n"
                                "    velo_error_code_t *velo__err)"
                              : "(velo_export_arena_t *, velo_arena_t *, "
                                "velo_cgproto, velo_cgptrmap *, "
                                "velo_error_code_t *)"));
    return seq;
}

/* The IN-converter of sum @p sumdecl, into the unit: mirror → internal
 * `velo_cgproto`, TRANSLATING the 1-based variant tag into the variant's
 * struct_index and the payload through the variant's own in-converter with
 * the shared map. `NONE` is None; a NULL payload under any variant tag is None
 * too (`obj` is the test, DEC-LG-7 — the same reading the out-converter gives
 * an OOM-latched `{tag, NULL}`); a tag outside the enum latches
 * VELO_ERROR_INVALID_ARGUMENT in the `default:` arm, which allocates NOTHING,
 * so the caller's arena is untouched (the library arena is rewound by the
 * wrapper regardless) and the body never runs on an uninitialised union arm.
 * A latched status on entry returns None (the wrapper discards everything on
 * a non-success status). */
static void
emit_export_in_sum_converter(cg_t *cg, const velo_ast_node_t *sumdecl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_export_sum_converter_sig(cg, sumdecl, EXPORT_DIR_IN, true));
    cx_push(cg, seq,
            cx_text(cg, "\n{\n"
                        "    velo_cgproto velo__o = {VELO_CGPROTO_NONE_TAG, "
                        "NULL};\n"
                        "    if (*velo__err != VELO_SUCCESS) {\n"
                        "        return velo__o;\n"
                        "    }\n"
                        "    switch (velo__src.tag) {\n"
                        "    case "));
    cx_push(cg, seq, cx_export_sum_tag_const(cg, sumdecl, NULL));
    cx_push(cg, seq, cx_text(cg, ":\n        return velo__o;\n"));
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vs = export_sum_variant(cg, sumdecl, i);
        if (vs == NULL) {
            cg_fail(cg, sumdecl, VELO_CG_UNSUPPORTED,
                    "'@export' reaches a sum whose variant names no struct "
                    "(the checker should have refused it)");
            return;
        }
        cx_push(cg, seq, cx_text(cg, "    case "));
        cx_push(cg, seq, cx_export_sum_tag_const(cg, sumdecl, v));
        cx_push(cg, seq, cx_text(cg, ":\n        velo__o.velo__obj = "));
        cx_push(cg, seq, cx_export_helper_name(cg, "in", vs));
        cx_push(cg, seq, cx_text(cg, "(velo__arena, velo__src.as."));
        cx_push(cg, seq, cx_ident(cg, v->text, v->text_len));
        cx_push(cg, seq,
                cx_textf(cg,
                         ",\n                                     velo__seen, "
                         "velo__err);\n"
                         "        velo__o.velo__tag = velo__o.velo__obj != "
                         "NULL ? %d : VELO_CGPROTO_NONE_TAG;\n"
                         "        return velo__o;\n",
                         struct_index(cg, vs)));
    }
    cx_push(cg, seq,
            cx_text(cg, "    default:\n"
                        "        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\n"
                        "        return velo__o;\n"
                        "    }\n}\n\n"));
    cx_write(cg, seq);
}

/* The OUT-converter of sum @p sumdecl, into the unit: internal `velo_cgproto`
 * → mirror, TRANSLATING struct_index back into the variant's 1-based tag and
 * the payload through the variant's out-converter with the shared map. `obj
 * == NULL` is NONE whatever the internal tag says — the None pair and an
 * OOM-latched `{tag, NULL}` alike (DEC-LG-7); an internal tag that is none of
 * this sum's variants cannot occur on a checked program (a sum value holds
 * only its variants) and latches INVALID_ARGUMENT rather than returning a
 * silent NONE, so a drift is loud — it surfaces on the wrapper's
 * out-parameter as VELO_ERROR_INVALID_ARGUMENT. A payload the variant's
 * converter could not copy (a latched OOM) leaves NONE; the wrapper discards
 * it. */
static void
emit_export_out_sum_converter(cg_t *cg, const velo_ast_node_t *sumdecl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_export_sum_converter_sig(cg, sumdecl, EXPORT_DIR_OUT, true));
    cx_push(cg, seq, cx_text(cg, "\n{\n    struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, " velo__o = {"));
    cx_push(cg, seq, cx_export_sum_tag_const(cg, sumdecl, NULL));
    cx_push(cg, seq,
            cx_text(cg, ", {NULL}};\n"
                        "    if (velo__src.velo__obj == NULL || *velo__err != "
                        "VELO_SUCCESS) {\n"
                        "        return velo__o;\n"
                        "    }\n"
                        "    switch (velo__src.velo__tag) {\n"));
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vs = export_sum_variant(cg, sumdecl, i);
        if (vs == NULL) {
            cg_fail(cg, sumdecl, VELO_CG_UNSUPPORTED,
                    "'@export' reaches a sum whose variant names no struct "
                    "(the checker should have refused it)");
            return;
        }
        cx_node_t *id = cx_ident(cg, v->text, v->text_len);
        cx_push(cg, seq,
                cx_textf(cg, "    case %d:\n        velo__o.as.",
                         struct_index(cg, vs)));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq, cx_export_helper_name(cg, "out", vs));
        cx_push(cg, seq,
                cx_text(cg, "(\n            velo__out, velo__arena, (const "
                            "struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, vs->mod_id, vs, NULL,
                             NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, " *)velo__src.velo__obj,\n"
                            "            velo__seen, velo__err);\n"
                            "        velo__o.tag = velo__o.as."));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, " != NULL ? "));
        cx_push(cg, seq, cx_export_sum_tag_const(cg, sumdecl, v));
        cx_push(cg, seq, cx_text(cg, " : "));
        cx_push(cg, seq, cx_export_sum_tag_const(cg, sumdecl, NULL));
        cx_push(cg, seq, cx_text(cg, ";\n        return velo__o;\n"));
    }
    cx_push(cg, seq,
            cx_text(cg, "    default:\n"
                        "        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\n"
                        "        return velo__o;\n"
                        "    }\n}\n\n"));
    cx_write(cg, seq);
}

/* The unit's whole converter surface for the closure @p et: the forward
 * declarations (every converter, so mutual recursion resolves), the `@align`
 * receipts for the mirrors (the request is granted by the C compiler, and a
 * target that does not grant it must FAIL TO COMPILE rather than hand a host
 * under-aligned instances — the same receipt emit_native_struct_def_one
 * leaves for the internal struct), the enum validators and the string field
 * in-copy, then the converter bodies. Nothing here when the closure is empty.
 */
void
emit_export_converters(cg_t *cg, const export_types_t *et)
{
    if (!export_types_any(et)) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* The `@export` struct converters: "
                        "mirror <-> internal,\n"
                        " * map-threaded so sharing and cycles cross intact. "
                        "See the generated header\n"
                        " * for the mirrors and velo/lang/cgexport.h for the "
                        "ownership contract. */\n"));
    for (size_t i = 0; i < et->nlists; i++) {
        /* The list converters' forward declarations and the element PIN: the
         * `items` pointee is asserted to be the element type this emitter
         * meant, so a drift between the mirror's spelling and the converter's
         * element arm (a `double *` mirror filled as int64) is a compile
         * error, as it is for a struct's scalar fields. The internal side
         * needs no twin: every list slot is an int64_t by construction. */
        const export_elem_t *e = &et->lists[i].elem;
        if ((et->lists[i].dirs & EXPORT_DIR_IN) != 0) {
            cx_push(cg, seq,
                    cx_export_list_converter_sig(cg, e, EXPORT_DIR_IN, false));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        if ((et->lists[i].dirs & EXPORT_DIR_OUT) != 0) {
            cx_push(cg, seq,
                    cx_export_list_converter_sig(cg, e, EXPORT_DIR_OUT, false));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        cx_push(cg, seq, cx_text(cg, "_Static_assert(_Generic((("));
        cx_push(cg, seq, cx_export_list_name(cg, e));
        cx_push(cg, seq, cx_text(cg, " *)0)->items, "));
        cx_push(cg, seq, cx_export_elem_type(cg, e));
        cx_push(cg, seq,
                cx_text(cg, e->ct == CT_STRUCT ? "*: 1, default: 0),\n"
                                                 "               \"List["
                                               : " *: 1, default: 0),\n"
                                                 "               \"List["));
        cx_push(cg, seq, cx_export_elem_tail(cg, e));
        cx_push(cg, seq,
                cx_text(cg, "]: the C mirror's element type drifted from the "
                            "unit's\");\n"));
    }
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 || d->kind != VELO_AST_SUM_DECL) {
            continue;
        }
        /* The SUM converters' forward declarations (S4) and THE VARIANT-COUNT
         * PIN: the tag enum's last member is asserted to be the variant count,
         * so an enum the header spells with a member more or fewer than the
         * switches the unit dispatches on is a compile error in the unit —
         * the header is regenerated with the unit, and this is what makes
         * "the two cannot drift" a compile-time fact (design §2.6). */
        if ((et->dirs[i] & EXPORT_DIR_IN) != 0) {
            cx_push(cg, seq,
                    cx_export_sum_converter_sig(cg, d, EXPORT_DIR_IN, false));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        if ((et->dirs[i] & EXPORT_DIR_OUT) != 0) {
            cx_push(cg, seq,
                    cx_export_sum_converter_sig(cg, d, EXPORT_DIR_OUT, false));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        cx_push(cg, seq, cx_text(cg, "_Static_assert((int)"));
        cx_push(cg, seq,
                cx_export_sum_tag_const(cg, d,
                                        d->items.count > 0
                                            ? d->items.items[d->items.count - 1]
                                            : NULL));
        cx_push(cg, seq,
                cx_textf(cg,
                         " == %d,\n               \"%.*s: the C mirror's tag "
                         "enum drifted from the sum's variants\");\n",
                         (int)d->items.count, (int)d->text_len, d->text));
    }
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 || d->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        if ((et->dirs[i] & EXPORT_DIR_IN) != 0) {
            cx_push(cg, seq,
                    cx_export_converter_sig(cg, d, EXPORT_DIR_IN, false));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        if ((et->dirs[i] & EXPORT_DIR_OUT) != 0) {
            cx_push(cg, seq,
                    cx_export_converter_sig(cg, d, EXPORT_DIR_OUT, false));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
        /* THE TYPE PINS (review finding): the by-name assignment is a compile
         * error for a NAME drift and for a str / struct-pointer type drift,
         * but an int64_t / double / enum mismatch between the mirror and the
         * internal struct would CONVERT silently. So each scalar / enum field
         * asserts, through _Generic, that the mirror's field has the mirror
         * type this emitter meant AND the unit's field has the internal type
         * it meant — the two spellings of one category, pinned at compile
         * time in the unit (every ISO C11 compiler the unit already needs). */
        for (size_t f = 0; f < d->items.count; f++) {
            const velo_ast_node_t *fld = d->items.items[f];
            cg_ctype_t ft = field_ctype(cg, d, NULL, fld);
            const velo_ast_node_t *fs = field_struct(cg, d, NULL, fld);
            if (!(ft == CT_INT || ft == CT_FLOAT || ft == CT_BOOL ||
                  (ft == CT_ENUM && fs != NULL))) {
                continue;
            }
            cx_node_t *fid = cx_ident(cg, fld->text, fld->text_len);
            cx_push(cg, seq, cx_text(cg, "_Static_assert(_Generic(((struct "));
            cx_push(cg, seq, cx_export_mirror_name(cg, d));
            cx_push(cg, seq, cx_text(cg, " *)0)->"));
            cx_push(cg, seq, fid);
            cx_push(cg, seq, cx_text(cg, ", "));
            if (ft == CT_ENUM) {
                cx_push(cg, seq, cx_text(cg, "enum "));
                cx_push(cg, seq, cx_export_mirror_name(cg, fs));
            } else {
                cx_push(cg, seq, cx_text(cg, ct_cname(ft)));
            }
            cx_push(cg, seq,
                    cx_text(cg, ": 1, default: 0) &&\n"
                                "                   _Generic(((struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, d->mod_id, d, NULL,
                                 NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *)0)->"));
            cx_push(cg, seq, fid);
            cx_push(cg, seq, cx_text(cg, ", "));
            if (ft == CT_ENUM) {
                cx_push(cg, seq, cx_text(cg, "enum "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_enum_cname, 0, fs, NULL, NULL,
                                     0, NULL));
            } else {
                cx_push(cg, seq, cx_text(cg, ct_cname(ft)));
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             ": 1, default: 0),\n"
                             "               \"%.*s.%.*s: the C mirror's field "
                             "type drifted from the unit's\");\n",
                             (int)d->text_len, d->text, (int)fld->text_len,
                             fld->text));
        }
        uint32_t want_align = struct_requested_align(d);
        if (want_align != 0) {
            cx_push(cg, seq, cx_text(cg, "_Static_assert(_Alignof(struct "));
            cx_push(cg, seq, cx_export_mirror_name(cg, d));
            cx_push(cg, seq,
                    cx_textf(cg, ") == %u,\n               \"@align[%u] on ",
                             want_align, want_align));
            cx_push(cg, seq, cx_text_n(cg, d->text, d->text_len));
            cx_push(cg, seq,
                    cx_text(cg, "'s C mirror was not granted by this "
                                "target\");\n"));
        }
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_write(cg, seq);
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 || d->kind != VELO_AST_ENUM_DECL) {
            continue;
        }
        /* THE VALUE PINS: the converters cast between the mirror enum and
         * the internal enum, which is value-preserving only while every
         * member has the same value on both sides; both are emitted from
         * `m->ival`, and this is what makes that a compile-time fact rather
         * than a reading of two emitters. */
        cx_node_t *pins = cx_seq(cg);
        for (size_t m = 0; m < d->items.count; m++) {
            const velo_ast_node_t *mem = d->items.items[m];
            cx_push(cg, pins, cx_text(cg, "_Static_assert((int64_t)"));
            cx_push(cg, pins, cx_export_mirror_name(cg, d));
            cx_push(cg, pins,
                    cx_textf(cg, "_%.*s == (int64_t)", (int)mem->text_len,
                             mem->text));
            cx_push(cg, pins,
                    cx_member_cname(cg, cg->user_prefix, 0, d, mem->text,
                                    mem->text_len));
            cx_push(cg, pins,
                    cx_textf(cg,
                             ",\n               \"%.*s.%.*s: the C mirror's "
                             "value drifted from the unit's\");\n",
                             (int)d->text_len, d->text, (int)mem->text_len,
                             mem->text));
        }
        if (d->items.count > 0) {
            cx_push(cg, pins, cx_text(cg, "\n"));
        }
        cx_write(cg, pins);
        if ((et->dirs[i] & EXPORT_DIR_IN) != 0) {
            emit_export_enum_validator(cg, d);
        }
    }
    if (export_types_need_in_str(cg, et)) {
        emit_export_in_str(cg);
    }
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 || d->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        if ((et->dirs[i] & EXPORT_DIR_IN) != 0) {
            emit_export_in_converter(cg, d);
        }
        if ((et->dirs[i] & EXPORT_DIR_OUT) != 0) {
            emit_export_out_converter(cg, d);
        }
    }
    for (size_t i = 0; i < et->count && !cg->failed; i++) {
        /* The SUM converters (S4), after the variants' struct converters they
         * dispatch into (the forward declarations above make the order a
         * matter of reading, as for the lists below). */
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 || d->kind != VELO_AST_SUM_DECL) {
            continue;
        }
        if ((et->dirs[i] & EXPORT_DIR_IN) != 0) {
            emit_export_in_sum_converter(cg, d);
        }
        if ((et->dirs[i] & EXPORT_DIR_OUT) != 0) {
            emit_export_out_sum_converter(cg, d);
        }
    }
    for (size_t i = 0; i < et->nlists; i++) {
        /* After the struct converters they call (and that call them — the
         * forward declarations above make the order a matter of reading). */
        if ((et->lists[i].dirs & EXPORT_DIR_IN) != 0) {
            emit_export_in_list_converter(cg, &et->lists[i].elem);
        }
        if ((et->lists[i].dirs & EXPORT_DIR_OUT) != 0) {
            emit_export_out_list_converter(cg, &et->lists[i].elem);
        }
    }
}
