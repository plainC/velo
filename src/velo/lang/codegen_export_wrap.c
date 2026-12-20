/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_export_wrap.c
 * @brief C backend, `--emit-lib`: shape tables, boot, wrappers and header.
 *
 * The read-only shape tables, the `<stem>_init` / `<stem>_fini` boot, the
 * per-export wrappers and the generated header.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen.h" /* VELO_LANG_CODEGEN_LIB_PREFIX_MAX */
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_export_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/meta.h"
#include "velo/types.h"

/* ---------------------------------------------------------------------------
 * THE SHAPE TABLES (design §4)
 *
 * Beside every mirror, a read-only `velo_export_shape_t` (a struct) or
 * `velo_export_sum_t` (a sum) — cgexport.h — describing the mirror's layout as
 * field KINDS and OFFSETS: `extern const velo_export_shape_t <stem>_shape_<T>;`
 * in the header, the definition in the unit. It is ONE MORE SPELLING OF THE
 * ONE WALK the mirror and the converters already take over a STRUCT_DECL's
 * `items` (cx_export_field_type's categories, row for row), and every number
 * in it is `offsetof` / `sizeof` on the mirror's own member, so the table
 * cannot disagree with the mirror it describes without failing to compile.
 *
 * WHO READS IT: velo/lang/exportvalue.c, the compiler-side GENERIC converter
 * between a VM `velo_lang_value_t` and a mirror. The VM struct value and the
 * mirror are both POSITIONAL images of the same declaration (field i of the
 * value <-> `fields[i]` here), so a reader that knows kinds and offsets — and
 * never which fields `Binary` has — can cross any exported value. That is what
 * keeps astvalue.c the single copy of node-shape knowledge while
 * the C mirror gets the same mapping for free. A host calling an export needs
 * none of this and may ignore it.
 *
 * NAMES: `<stem>_shape_<tail>` / `<stem>_sum_<tail>` are PUBLIC (a host — the
 * compiler — names them), on R68's single-underscore rule; the field and
 * variant arrays behind them are unit-private `fields` / `variants` helpers
 * (cx_export_helper_name), which no export can spell. A public table shares C's
 * ORDINARY identifier namespace with the exports, so an `@export` task named
 * `shape_Point` beside a struct `Point` would redefine the table —
 * export_check_ordinary_names refuses that by name (naming.md R72).
 * ------------------------------------------------------------------------ */

/* `<stem>_shape_<tail>` / `<stem>_sum_<tail>`: the PUBLIC table of @p decl (a
 * STRUCT_DECL or SUM_DECL). */
static cx_node_t *
cx_export_table_name(cg_t *cg, const velo_ast_node_t *decl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "%s_%s_", cg->lib_prefix,
                     decl->kind == VELO_AST_SUM_DECL ? "sum" : "shape"));
    cx_push(cg, seq, cx_export_mirror_tail(cg, decl));
    return seq;
}

/* The `VELO_EXPORT_KIND_*` spelling of one list ELEMENT, the twin of
 * cx_export_elem_type over export_elem_t's categories. */
static const char *
export_elem_kind_name(const export_elem_t *e)
{
    switch (e->ct) {
    case CT_INT:
        return "VELO_EXPORT_KIND_INT";
    case CT_FLOAT:
        return "VELO_EXPORT_KIND_FLOAT";
    case CT_BOOL:
        return "VELO_EXPORT_KIND_BOOL";
    case CT_STRING:
        return "VELO_EXPORT_KIND_STR";
    case CT_ENUM:
        return "VELO_EXPORT_KIND_ENUM";
    case CT_STRUCT:
        return "VELO_EXPORT_KIND_STRUCT";
    default:
        return "VELO_EXPORT_KIND_SUM"; /* CT_SUM: a sum element (S4) */
    }
}

/* `&<stem>_shape_<S>` for a struct, `&<stem>_sum_<X>` for a sum, `NULL` for
 * no declaration or one of the other kind — the `sub` / `sum` member of a
 * field row, @p which being the kind that slot takes (VELO_AST_STRUCT_DECL for
 * `sub`, VELO_AST_SUM_DECL for `sum`). */
static cx_node_t *
cx_export_table_ref(cg_t *cg, const velo_ast_node_t *decl, int which)
{
    if (decl == NULL || decl->kind != which) {
        return cx_text(cg, "NULL");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "&"));
    cx_push(cg, seq, cx_export_table_name(cg, decl));
    return seq;
}

static cx_node_t *cx_export_velo_name(cg_t *cg, const velo_ast_node_t *decl);

/* The enum whose table field @p f of struct @p sdecl's shape row points at —
 * an enum field, or a list field of an enum — or NULL. Read by
 * emit_export_shape_field (the row's `enm`) and export_enum_table_used (which
 * tables are emitted), so the two cannot disagree. */
static const velo_ast_node_t *
export_field_enum(cg_t *cg, const velo_ast_node_t *sdecl,
                  const velo_ast_node_t *f)
{
    cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
    if (ft == CT_ENUM) {
        return field_struct(cg, sdecl, NULL, f);
    }
    if (ft == CT_LIST_I64) {
        export_elem_t e = export_list_elem(field_type(sdecl, NULL, f));
        return e.ct == CT_ENUM ? e.decl : NULL;
    }
    return NULL;
}

/* ONE ROW of a shape table's field array for field @p f of struct @p sdecl —
 * `{"name", offsetof, sizeof, kind, elem_kind, elem_size, sub, sum, enm}` —
 * over exactly cx_export_field_type's categories, so the two cannot describe a
 * field differently (a category one spells and the other does not is the
 * cg_fail below, never a silently wrong row). */
static void
emit_export_shape_field(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *sdecl,
                        const velo_ast_node_t *f)
{
    cg_ctype_t ft = field_ctype(cg, sdecl, NULL, f);
    const velo_ast_node_t *fs = field_struct(cg, sdecl, NULL, f);
    const char *kind = NULL;
    const char *elem_kind = "0";
    const velo_ast_node_t *sub = NULL;
    const velo_ast_node_t *sum = NULL;
    const velo_ast_node_t *enm = export_field_enum(cg, sdecl, f);
    export_elem_t e = {CT_OTHER, NULL, false};
    switch (ft) {
    case CT_INT:
        /* A `bool` field is CT_INT internally (S2: field_ctype routes the
         * annotation through the @extern table) — the KIND stays bool, the
         * storage width (`sizeof`) says int64_t. */
        kind = export_field_is_bool(f) ? "VELO_EXPORT_KIND_BOOL"
                                       : "VELO_EXPORT_KIND_INT";
        break;
    case CT_FLOAT:
        kind = "VELO_EXPORT_KIND_FLOAT";
        break;
    case CT_BOOL:
        kind = "VELO_EXPORT_KIND_BOOL";
        break;
    case CT_STRING:
        kind = "VELO_EXPORT_KIND_STR";
        break;
    case CT_ENUM:
        kind = fs != NULL ? "VELO_EXPORT_KIND_ENUM" : NULL;
        break;
    case CT_STRUCT:
        kind = fs != NULL ? "VELO_EXPORT_KIND_STRUCT" : NULL;
        sub = fs;
        break;
    case CT_LIST_I64:
        e = export_list_elem(field_type(sdecl, NULL, f));
        if (e.ct != CT_OTHER) {
            kind = "VELO_EXPORT_KIND_LIST";
            elem_kind = export_elem_kind_name(&e);
            sub = e.ct == CT_STRUCT ? e.decl : NULL;
            sum = e.ct == CT_SUM ? e.decl : NULL;
        }
        break;
    case CT_SUM:
        sum = sum_decl_of_type(field_type(sdecl, NULL, f));
        kind = sum != NULL ? "VELO_EXPORT_KIND_SUM" : NULL;
        break;
    default:
        break;
    }
    if (kind == NULL) {
        cg_fail(cg, f, VELO_CG_UNSUPPORTED,
                "'@export' reaches a struct field the shape table has no "
                "kind for (the checker should have refused it)");
        return;
    }
    cx_node_t *fid = cx_ident(cg, f->text, f->text_len);
    cx_push(cg, seq,
            cx_textf(cg, "    {\"%.*s\", (uint32_t)offsetof(struct ",
                     (int)f->text_len, f->text));
    cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, fid);
    cx_push(cg, seq, cx_text(cg, "), (uint32_t)sizeof(((struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, " *)0)->"));
    cx_push(cg, seq, fid);
    cx_push(cg, seq, cx_textf(cg, "),\n     %s, %s, ", kind, elem_kind));
    if (ft == CT_LIST_I64) {
        cx_push(cg, seq, cx_text(cg, "(uint32_t)sizeof(*((struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
        cx_push(cg, seq, cx_text(cg, " *)0)->"));
        cx_push(cg, seq, fid);
        cx_push(cg, seq, cx_text(cg, ".items), "));
    } else {
        cx_push(cg, seq, cx_text(cg, "0, "));
    }
    cx_push(cg, seq, cx_export_table_ref(cg, sub, VELO_AST_STRUCT_DECL));
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, cx_export_table_ref(cg, sum, VELO_AST_SUM_DECL));
    cx_push(cg, seq, cx_text(cg, ", "));
    if (enm != NULL) {
        /* The enum's own table (review finding, S1): the unit-private
         * `enum` helper, emitted before every field array. */
        cx_push(cg, seq, cx_text(cg, "&"));
        cx_push(cg, seq, cx_export_helper_name(cg, "enum", enm));
    } else {
        cx_push(cg, seq, cx_text(cg, "NULL"));
    }
    cx_push(cg, seq, cx_text(cg, "},\n"));
}

/* Does a struct of the closure @p et point a shape-table field at enum
 * @p edecl's table (export_field_enum)? An enum reached only as a parameter, a
 * return or a top-level list element has no reader, and its table would be an
 * unused static object (fatal under -Wunused-const-variable). */
static bool
export_enum_table_used(cg_t *cg, const export_types_t *et,
                       const velo_ast_node_t *edecl)
{
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 || d->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        for (size_t k = 0; k < d->items.count; k++) {
            if (export_field_enum(cg, d, d->items.items[k]) == edecl) {
                return true;
            }
        }
    }
    return false;
}

/* The ENUM table of @p edecl, into the unit (review finding, S1): the member
 * values in declaration order and the `@flags` bit, unit-private (only the
 * field arrays of this unit point at it) — the shape-table twin of
 * emit_export_enum_validator, so a reader through the tables refuses exactly
 * the ordinals the generated in-converter refuses. */
static void
emit_export_enum_table(cg_t *cg, const velo_ast_node_t *edecl)
{
    uint32_t mask = 0;
    bool flags =
        velo_lang_meta_enum_derives(edecl, &mask, NULL) == VELO_SUCCESS &&
        (mask & VELO_LANG_META_ENUM_FLAGS) != 0;
    cx_node_t *seq = cx_seq(cg);
    if (edecl->items.count > 0) {
        cx_push(cg, seq, cx_text(cg, "static const int64_t "));
        cx_push(cg, seq, cx_export_helper_name(cg, "enumvals", edecl));
        cx_push(cg, seq, cx_text(cg, "[] = {"));
        for (size_t i = 0; i < edecl->items.count; i++) {
            cx_push(cg, seq,
                    cx_textf(cg, "%s%d", i > 0 ? ", " : "",
                             (int)edecl->items.items[i]->ival));
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
    }
    cx_push(cg, seq, cx_text(cg, "static const velo_export_enum_t "));
    cx_push(cg, seq, cx_export_helper_name(cg, "enum", edecl));
    cx_push(cg, seq, cx_text(cg, " = {"));
    cx_push(cg, seq, cx_export_velo_name(cg, edecl));
    cx_push(cg, seq, cx_textf(cg, ", %u, ", (unsigned)edecl->items.count));
    if (edecl->items.count > 0) {
        cx_push(cg, seq, cx_export_helper_name(cg, "enumvals", edecl));
    } else {
        cx_push(cg, seq, cx_text(cg, "NULL"));
    }
    cx_push(cg, seq, cx_textf(cg, ", %s};\n\n", flags ? "true" : "false"));
    cx_write(cg, seq);
}

/* The velo spelling of @p decl's name for a table's `velo_name` — `Point`, or
 * `ast.Binary` for an imported module's type: the name a reader resolves the
 * table against (by the part after the dot) and a diagnostic prints whole. */
static cx_node_t *
cx_export_velo_name(cg_t *cg, const velo_ast_node_t *decl)
{
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts_dotted(cg, decl, &mod, &modlen, &name, &namelen);
    if (mod != NULL) {
        return cx_textf(cg, "\"%.*s.%.*s\"", (int)modlen, mod, (int)namelen,
                        name);
    }
    return cx_textf(cg, "\"%.*s\"", (int)namelen, name);
}

/* The shape table of struct @p sdecl, into the unit: the field array (static)
 * and the public shape. A field-less struct has `nfields` 0 and no array —
 * its mirror's placeholder member is ISO C's, not the declaration's. */
static void
emit_export_shape_table(cg_t *cg, const velo_ast_node_t *sdecl)
{
    cx_node_t *seq = cx_seq(cg);
    if (sdecl->items.count > 0) {
        cx_push(cg, seq, cx_text(cg, "static const velo_export_field_t "));
        cx_push(cg, seq, cx_export_helper_name(cg, "fields", sdecl));
        cx_push(cg, seq, cx_text(cg, "[] = {\n"));
        for (size_t i = 0; i < sdecl->items.count && !cg->failed; i++) {
            emit_export_shape_field(cg, seq, sdecl, sdecl->items.items[i]);
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
    }
    cx_push(cg, seq, cx_text(cg, "const velo_export_shape_t "));
    cx_push(cg, seq, cx_export_table_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, " = {"));
    cx_push(cg, seq, cx_export_velo_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, ", (uint32_t)sizeof(struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
    cx_push(cg, seq, cx_text(cg, "), (uint32_t)_Alignof(struct "));
    cx_push(cg, seq, cx_export_mirror_name(cg, sdecl));
    cx_push(cg, seq, cx_textf(cg, "), %u, ", (unsigned)sdecl->items.count));
    if (sdecl->items.count > 0) {
        cx_push(cg, seq, cx_export_helper_name(cg, "fields", sdecl));
    } else {
        cx_push(cg, seq, cx_text(cg, "NULL"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n\n"));
    cx_write(cg, seq);
}

/* The sum table of @p sumdecl, into the unit: the variant array (static, by
 * PUBLIC tag — `variants[tag - 1]`, the same 1-based declaration order the tag
 * enum spells) and the public table with the `tag` / `as` members' offsets. */
static void
emit_export_sum_table(cg_t *cg, const velo_ast_node_t *sumdecl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static const velo_export_shape_t *const "));
    cx_push(cg, seq, cx_export_helper_name(cg, "variants", sumdecl));
    cx_push(cg, seq, cx_text(cg, "[] = {\n"));
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *vs = export_sum_variant(cg, sumdecl, i);
        if (vs == NULL) {
            cg_fail(cg, sumdecl, VELO_CG_UNSUPPORTED,
                    "'@export' reaches a sum whose variant names no struct "
                    "(the checker should have refused it)");
            return;
        }
        cx_push(cg, seq, cx_text(cg, "    &"));
        cx_push(cg, seq, cx_export_table_name(cg, vs));
        cx_push(cg, seq, cx_text(cg, ",\n"));
    }
    cx_push(cg, seq, cx_text(cg, "};\nconst velo_export_sum_t "));
    cx_push(cg, seq, cx_export_table_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, " = {"));
    cx_push(cg, seq, cx_export_velo_name(cg, sumdecl));
    cx_node_t *mirror = cx_export_mirror_name(cg, sumdecl);
    cx_push(cg, seq, cx_text(cg, ", (uint32_t)sizeof(struct "));
    cx_push(cg, seq, mirror);
    cx_push(cg, seq, cx_text(cg, "),\n    (uint32_t)offsetof(struct "));
    cx_push(cg, seq, mirror);
    cx_push(cg, seq, cx_text(cg, ", tag), (uint32_t)sizeof(((struct "));
    cx_push(cg, seq, mirror);
    cx_push(cg, seq,
            cx_text(cg, " *)0)->tag),\n    (uint32_t)offsetof(struct "));
    cx_push(cg, seq, mirror);
    cx_push(cg, seq,
            cx_textf(cg, ", as), %u, ", (unsigned)sumdecl->items.count));
    cx_push(cg, seq, cx_export_helper_name(cg, "variants", sumdecl));
    cx_push(cg, seq, cx_text(cg, "};\n\n"));
    cx_write(cg, seq);
}

/* The shape-table section of the UNIT: a layout pin per list mirror (every
 * `struct <stem>_List_<T>` is read through velo_export_list_view_t, so each is
 * asserted to have its layout), then a table per struct and per sum of the
 * closure, in program declaration order. Only when the closure holds a type
 * at all — a scalar-only or str-only unit is byte-identical to S4's. */
void
emit_export_shape_tables(cg_t *cg, const export_types_t *et)
{
    if (!export_types_any(et)) {
        return;
    }
    cx_node_t *lead = cx_seq(cg);
    cx_push(cg, lead,
            cx_text(cg, "/* The `@export` shape tables: the "
                        "mirrors' layouts as field kinds\n"
                        " * and offsets, for velo/lang/exportvalue.c's generic "
                        "VM-value <-> mirror converter.\n"
                        " * Every number is offsetof/sizeof on the mirror "
                        "itself. */\n"));
    for (size_t i = 0; i < et->nlists; i++) {
        const export_elem_t *e = &et->lists[i].elem;
        cx_node_t *ln = cx_export_list_name(cg, e);
        cx_push(cg, lead, cx_text(cg, "_Static_assert(offsetof("));
        cx_push(cg, lead, ln);
        cx_push(cg, lead,
                cx_text(cg, ", items) == offsetof(velo_export_list_view_t, "
                            "items) &&\n               offsetof("));
        cx_push(cg, lead, ln);
        cx_push(cg, lead,
                cx_text(cg, ", len) == offsetof(velo_export_list_view_t, "
                            "len) &&\n               sizeof("));
        cx_push(cg, lead, ln);
        cx_push(cg, lead,
                cx_text(cg, ") == sizeof(velo_export_list_view_t),\n"
                            "               \"List["));
        cx_push(cg, lead, cx_export_elem_tail(cg, e));
        cx_push(cg, lead,
                cx_text(cg, "]: the list mirror's layout drifted from "
                            "velo_export_list_view_t\");\n"));
    }
    cx_push(cg, lead, cx_text(cg, "\n"));
    cx_write(cg, lead);
    for (size_t i = 0; i < et->count && !cg->failed; i++) {
        /* The enum tables first: a field array points at them. */
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_ENUM_DECL &&
            export_enum_table_used(cg, et, d)) {
            emit_export_enum_table(cg, d);
        }
    }
    for (size_t i = 0; i < et->count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_STRUCT_DECL) {
            emit_export_shape_table(cg, d);
        }
    }
    for (size_t i = 0; i < et->count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] != 0 && d->kind == VELO_AST_SUM_DECL) {
            emit_export_sum_table(cg, d);
        }
    }
}

/* The shape-table section of the HEADER: one `extern const` declaration per
 * struct and per sum of the closure, after the mirrors they describe. */
static void
emit_export_shape_decls(cg_t *cg, const export_types_t *et)
{
    bool any = false;
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        any = any || (et->dirs[i] != 0 && (d->kind == VELO_AST_STRUCT_DECL ||
                                           d->kind == VELO_AST_SUM_DECL));
    }
    if (!any) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg,
                    "/* THE SHAPE TABLES: each mirror's layout "
                    "as field kinds and\n"
                    " * offsets (velo_export_shape_t / velo_export_sum_t, "
                    "cgexport.h), generated from the\n"
                    " * same declaration as the mirror and pinned with "
                    "offsetof/sizeof on it. Read by\n"
                    " * velo/lang/exportvalue.h's generic converter; a host "
                    "calling the functions\n"
                    " * below needs none of them. */\n"));
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0 ||
            (d->kind != VELO_AST_STRUCT_DECL && d->kind != VELO_AST_SUM_DECL)) {
            continue;
        }
        cx_push(cg, seq,
                cx_text(cg, d->kind == VELO_AST_SUM_DECL
                                ? "extern const velo_export_sum_t "
                                : "extern const velo_export_shape_t "));
        cx_push(cg, seq, cx_export_table_name(cg, d));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_write(cg, seq);
}

/* The threaded runtime prefix an emitted native function takes, as ARGUMENTS
 * from the wrapper's own library context. It must match lower_native_signature
 * chain for chain — arena, files, chans, sockets, err — which is why it is
 * written next to a comment saying so rather than left to be noticed. */
static cx_node_t *
cx_export_call_prefix(cg_t *cg, bool *first)
{
    static const char *const nothing = "";
    cx_node_t *seq = cx_seq(cg);
    const char *pieces[5] = {nothing, nothing, nothing, nothing, nothing};
    size_t n = 0;
    if (native_uses_arena(cg)) {
        pieces[n++] = "velo__arena";
    }
    if (cg->native_has_files) {
        pieces[n++] = "&velo__lib.velo__files";
    }
    if (cg->native_has_channels) {
        pieces[n++] = "&velo__lib.velo__chans";
    }
    if (cg->native_has_sockets) {
        pieces[n++] = "&velo__lib.velo__sockets";
    }
    if (cg->native_has_fallible) {
        pieces[n++] = "velo__err";
    }
    for (size_t i = 0; i < n; i++) {
        cx_push(cg, seq, cx_textf(cg, "%s%s", *first ? "" : ", ", pieces[i]));
        *first = false;
    }
    return seq;
}

/*
 * THE EMBEDDING BOOT, and what it is a subtraction FROM.
 *
 * tests/system/codegen_driver.c brings a generated PROGRAM up in seven steps:
 * calloc the entry task struct, init its task header, mark it READY, hand it
 * to velo_cg_run_task (which creates a scheduler, attaches a worker, creates a
 * one-core engine, queues the task and runs the tick loop), read the result,
 * read the fault, destroy the header. Everything a program needs at run time
 * is a MEMBER of that one task struct — arena, file/chan/socket pools, the
 * error latch, the fault-site index — and the run_fn's prologue/epilogue
 * brackets them.
 *
 * A SYNC export needs exactly the members and NONE of the engine. An `@export`
 * task lowers to an ordinary C function (export_task_ok enforces it), so there
 * is no task header to init, nothing to queue, and no tick loop to run: the
 * host's own thread is the one that runs the body. So this boot is the run_fn
 * prologue and epilogue, lifted out of a task and given a lifetime the host
 * controls — and velo_cg_run_task is deliberately NOT called. Calling it would
 * mean velo_init, which resets the scheduler id space (engine.c) and would
 * stamp on a host that already has an engine of its own.
 *
 * LIFETIME. The pools and the arena live for the LIBRARY, not the call: an
 * arena created and destroyed per call would malloc a chunk per call, and the
 * arena's own mark/rewind is the documented answer for a nested scratch scope.
 * So `<stem>_init` creates them, each wrapper marks the arena on entry and
 * rewinds on exit (nothing escapes — only C scalars cross), and `<stem>_fini`
 * frees them. Both halves are IDEMPOTENT, and the `velo__ready` flag they
 * carry is load-bearing beyond that: a call made before init is a named fault
 * on the out-parameter rather than a walk through an uninitialised arena.
 *
 * NOT THREAD-SAFE, by construction and stated in the header: one library
 * context, one arena, one set of pools. Two host threads calling exported
 * functions concurrently share all three. A per-thread context is EMB2+ work
 * with a real design question attached (whose arena does a `str` return come
 * from), and inventing half of it here would be worse than saying so.
 */
void
emit_export_boot(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* The embedding context: what the driver's entry "
                        "task struct used to\n"
                        " * hold, with a lifetime the host controls. See "
                        "<stem>_init below. */\n"
                        "static struct {\n"
                        "    bool velo__ready;\n"
                        "    bool velo__busy; /* a call is running: a "
                        "re-entrant one is refused (DEC-X-10) */\n"));
    if (native_uses_arena(cg)) {
        cx_push(cg, seq, cx_text(cg, "    velo_arena_t velo__arena;\n"));
    }
    if (cg->native_has_files) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_file_pool_t velo__files;\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, "    velo_chan_pool_t velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_socket_pool_t velo__sockets;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "} velo__lib;\n\n"));

    /* init. It returns `bool` although nothing it does today can fail
     * (velo_arena_init is void and the pools are calloc'd with the struct):
     * the failure channel is part of the ABI so that adding a pool that CAN
     * fail does not move every host's call site. */
    cx_push(cg, seq, cx_text(cg, "bool\n"));
    cx_push(cg, seq, cx_textf(cg, "%s_init(void)\n{\n", cg->lib_prefix));
    cx_push(cg, seq,
            cx_text(cg, "    if (velo__lib.velo__ready) {\n"
                        "        return true; /* idempotent */\n"
                        "    }\n"));
    if (native_uses_arena(cg)) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_arena_init(&velo__lib.velo__arena, 0);"
                            "\n"));
    }
    cx_push(cg, seq,
            cx_text(cg, "    velo__lib.velo__busy = false;\n"
                        "    velo__lib.velo__ready = true;\n"
                        "    return true;\n}\n\n"));

    /* fini */
    cx_push(cg, seq, cx_text(cg, "void\n"));
    cx_push(cg, seq, cx_textf(cg, "%s_fini(void)\n{\n", cg->lib_prefix));
    cx_push(cg, seq,
            cx_text(cg, "    if (!velo__lib.velo__ready) {\n"
                        "        return; /* idempotent */\n"
                        "    }\n"));
    /* A RE-ENTRANT fini IS REFUSED (cgexport.h rule 5). A host callback that
     * tears the library down while an exported call is running would free the
     * arena chunk the body is allocating from and the wrapper then rewinds —
     * an ASan-confirmed heap-use-after-free in a review probe. The busy flag
     * already names the state; honouring it here is what makes the header's
     * "a re-entrant call is refused" true of the boot pair too. */
    cx_push(cg, seq,
            cx_text(cg, "    if (velo__lib.velo__busy) {\n"
                        "        return; /* re-entrant: an exported call is "
                        "running (DEC-X-10) */\n"
                        "    }\n"));
    if (cg->native_has_files) {
        cx_push(cg, seq,
                cx_text(cg,
                        "    velo_lang_file_pool_free(&velo__lib.velo__files);"
                        "\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_chan_pool_free(&velo__lib.velo__chans);"
                            "\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_lang_socket_pool_free("
                            "&velo__lib.velo__sockets);\n"));
    }
    if (native_uses_arena(cg)) {
        /* POOLS FIRST, ARENA LAST — DELIBERATELY THE OPPOSITE of the entry
         * task's epilogue (emit_native_main_task, which frees the arena and
         * then the pools). A pool free is not a plain deallocation: a channel
         * pool runs each undelivered slot's destructor, and that destructor is
         * the one thing here that could read arena memory. Nothing does today
         * (a file pool's records are malloc'd, and lib mode is sync-only, so
         * no by-ref channel envelope exists), which is exactly why the order
         * is written down rather than left to be noticed. */
        cx_push(cg, seq,
                cx_text(cg, "    velo_arena_fini(&velo__lib.velo__arena);\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    velo__lib.velo__ready = false;\n}\n\n"));
    cx_write(cg, seq);
}

/* One exported wrapper: the C-shaped entry that brackets a call to the plain
 * emitted function with the per-call context its signature demands — and, for
 * a by-reference signature, the two copies that ARE the ownership contract
 * (cgexport.h): every string / struct argument is deep-copied INTO the library
 * arena before the body runs (rule 1 — the body never sees host memory), and a
 * string / struct result is deep-copied OUT into the caller's arena after it
 * (rule 2), ONLY on success (rule 3 — the library's post-OOM sentinel
 * `velo_cg_oom_str` can be a body's return value only under a latched fault,
 * and must never reach a host). A struct crosses through the generated
 * converters (emit_export_converters), map-threaded across EVERY argument of
 * one call — two parameters naming the same host struct are the same object
 * inside — and across the whole result. */
void
emit_export_wrapper(cg_t *cg, const velo_ast_node_t *task)
{
    cg_ctype_t ret = task_ret_ctype(cg, task);
    const velo_ast_node_t *rdecl = export_ret_decl(cg, task);
    bool byref = export_sig_has_byref(cg, task);
    bool ret_byref = export_ct_byref(ret);
    /* The wrapper binds a LATCH whenever the body can fault OR a value crosses
     * by reference: the in-copy allocates (velo_cgstr_dup), and velo_cgalloc
     * with no latch bound reports in place and _Exit()s — the right posture
     * for a program, the wrong one for a library a host embeds. With the
     * latch bound, an OOM in the in-copy is a VELO_ERROR_OUT_OF_MEMORY fault
     * on the out-parameter like any other. */
    bool latch = cg->native_has_fallible || byref;
    /* The result's list element (CT_OTHER unless the return IS a list): the
     * out-copy's converter name and whether it threads a map hang on it. */
    export_elem_t relem = export_list_elem(task_ret_type(task));
    /* Does any argument's in-copy thread the identity MAP — a struct, a sum
     * (its payload is a struct, S4), or a list OF either? A list of scalars /
     * strings / enums has nothing to identity-map and its converter takes no
     * map parameter. */
    bool any_mapped_param = false;
    bool has_byref_param = false;
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cg_ctype_t pct = param_ctype(cg, p);
        export_elem_t pe = export_list_elem(export_param_type(p));
        any_mapped_param = any_mapped_param || pct == CT_STRUCT ||
                           pct == CT_SUM ||
                           (pct == CT_LIST_I64 && export_elem_mapped(&pe));
        has_byref_param = has_byref_param || export_ct_byref(pct);
    }
    cx_node_t *seq = cx_seq(cg);
    emit_doc_comment(cg, task->doc, task->doc_len);
    cx_push(cg, seq,
            cx_export_mirror_type(cg, task, ret, rdecl, task_ret_type(task),
                                  false));
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_push(cg, seq, cx_export_cname(cg, task));
    cx_push(cg, seq, cx_export_params(cg, task));
    cx_push(cg, seq, cx_text(cg, "\n{\n"));
    if (ret == CT_LIST_I64) {
        /* THE LIST ZERO, declared first (cx_export_zero: every refused path
         * below returns `velo__o`, and there is no portable one-expression
         * spelling of `{NULL, 0}` for each element type). */
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq, cx_export_list_name(cg, &relem));
        cx_push(cg, seq, cx_text(cg, " velo__o = {("));
        cx_push(cg, seq, cx_export_elem_type(cg, &relem));
        cx_push(
            cg, seq,
            cx_text(cg, relem.ct == CT_STRUCT ? "*)0, 0};\n" : " *)0, 0};\n"));
    }
    if (ret == CT_SUM) {
        /* THE SUM ZERO (S4), declared first for the same reason as the list's:
         * `{<stem>_X_NONE, {NULL}}` is a braced initialiser, not an
         * expression, so every refused path returns this `velo__o`. */
        cx_push(cg, seq, cx_text(cg, "    struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, rdecl));
        cx_push(cg, seq, cx_text(cg, " velo__o = {"));
        cx_push(cg, seq, cx_export_sum_tag_const(cg, rdecl, NULL));
        cx_push(cg, seq, cx_text(cg, ", {NULL}};\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    velo_export_err_clear(velo__eout);\n"));
    cx_export_refuse(cg, seq, ret, cx_text(cg, "!velo__lib.velo__ready"));
    /* RE-ENTRANCY IS REFUSED, NOT UNDEFINED (DEC-X-10). A velo body reaches C
     * only through `@extern`, so a re-entrant call is a host callback (or a
     * signal handler) calling back in while the library arena is marked and
     * the thread-local latch is bound to THIS frame's status: letting it run
     * would nest a second mark/rewind and rebind the latch, and the outer
     * call's rewind would then free the inner call's in-copies under it. */
    cx_export_refuse(cg, seq, ret, cx_text(cg, "velo__lib.velo__busy"));
    if (byref) {
        /* The result arena is mandatory on a by-reference signature: a NULL
         * is a named fault (cgexport.h rule 5), never a NULL dereference in
         * the out-copy. */
        cx_export_refuse(cg, seq, ret, cx_text(cg, "velo__out == NULL"));
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cg_ctype_t pct = param_ctype(cg, p);
        if (pct == CT_ENUM) {
            /* An enum ORDINAL the declaration does not have is the enum twin
             * of the malformed string below: a named fault at the boundary,
             * never a value the body's `match` was not written for. */
            cx_node_t *cond = cx_seq(cg);
            cx_push(cg, cond, cx_text(cg, "!"));
            cx_push(
                cg, cond,
                cx_export_helper_name(cg, "enum_ok", export_param_decl(cg, p)));
            cx_push(cg, cond, cx_text(cg, "((int64_t)"));
            cx_push(cg, cond, cx_ident(cg, p->text, p->text_len));
            cx_push(cg, cond, cx_text(cg, ")"));
            cx_export_refuse(cg, seq, ret, cond);
            continue;
        }
        if (pct != CT_STRING) {
            continue;
        }
        /* The two malformed string values (rule 5): a negative `len` (the
         * in-copy would allocate `(size_t)len + 1` — zero bytes for -1 — and
         * then write the terminator at `buf[len]`, out of bounds inside the
         * arena chunk where no sanitizer sees it; a review measured -5
         * surfacing as a wrong-code OOM), and `bytes == NULL && len != 0`.
         * A NULL with len 0 is a legal empty string. */
        cx_node_t *cond = cx_seq(cg);
        cx_push(cg, cond, cx_ident(cg, p->text, p->text_len));
        cx_push(cg, cond, cx_text(cg, ".len < 0 || ("));
        cx_push(cg, cond, cx_ident(cg, p->text, p->text_len));
        cx_push(cg, cond, cx_text(cg, ".bytes == NULL && "));
        cx_push(cg, cond, cx_ident(cg, p->text, p->text_len));
        cx_push(cg, cond, cx_text(cg, ".len != 0)"));
        cx_export_refuse(cg, seq, ret, cond);
    }
    cx_push(cg, seq, cx_text(cg, "    velo__lib.velo__busy = true;\n"));
    if (native_uses_arena(cg)) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_arena_t *velo__arena = "
                            "&velo__lib.velo__arena;\n"
                            "    velo_arena_mark_t velo__mark = "
                            "velo_arena_mark(velo__arena);\n"));
    }
    if (latch) {
        /* The per-call latch is a LOCAL, not a member of velo__lib: it is
         * per-call state. The thread-local binding must not outlive it —
         * see the unbind after the call. The site slot is reset only where a
         * fault-site table exists to read it back (native_has_fallible); a
         * by-reference-only latch reports position-lessly. */
        cx_push(cg, seq,
                cx_text(cg, "    velo_error_code_t velo__status = "
                            "VELO_SUCCESS;\n"
                            "    velo_error_code_t *velo__err = "
                            "&velo__status;\n"));
        if (cg->native_has_fallible) {
            cx_push(cg, seq, cx_text(cg, "    velo_cgsite_reset();\n"));
            cx_push(cg, seq, cx_text(cg, "    velo_cgmsg_reset();\n"));
        }
        cx_push(cg, seq, cx_text(cg, "    velo_cgerr_bind(velo__err);\n"));
    } else if (native_uses_arena(cg)) {
        /* The infallible task still ALLOCATES, so the latch must be bound to
         * NULL rather than left holding whatever a previous call left — the
         * same reason emit_err_bind emits this arm at a task entry. */
        cx_push(cg, seq, cx_text(cg, "    velo_cgerr_bind(NULL);\n"));
    }
    /* THE IN-COPIES (rule 1). A string: a stack view over the host's bytes,
     * deep-copied by velo_cgstr_dup into the library arena — a fresh header
     * AND a fresh NUL-terminated buffer, so the body never holds a pointer
     * into host memory and the host may free its buffer the moment the call
     * returns. velo_cgstr_dup is NULL-safe on the HEADER, not the bytes, which
     * is why a legal `{NULL, 0}` is viewed through "" first. A struct: its
     * generated in-converter, every struct argument of the call sharing ONE
     * src->copy map (`velo__iseen`), so sharing between arguments is
     * preserved exactly as sharing within one. */
    if (any_mapped_param) {
        cx_push(cg, seq,
                cx_text(cg,
                        "    velo_cgptrmap velo__iseen = {(const void **)0, "
                        "(void **)0, 0, 0};\n"));
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cg_ctype_t pct = param_ctype(cg, p);
        if (!export_ct_byref(pct)) {
            continue;
        }
        cx_node_t *id = cx_ident(cg, p->text, p->text_len);
        if (pct == CT_LIST_I64) {
            /* A list: its in-converter (S3) — malformed `{items, len}` is a
             * latched INVALID_ARGUMENT inside it, and a list of structs shares
             * the call's one map with every struct argument beside it. */
            export_elem_t e = export_list_elem(export_param_type(p));
            cx_push(cg, seq, cx_text(cg, "    velo_list_i64 *velo__a_"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq, cx_export_list_helper_name(cg, "in", &e));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, "));
            cx_push(cg, seq, id);
            cx_push(cg, seq,
                    cx_text(cg, export_elem_mapped(&e)
                                    ? ", &velo__iseen, velo__err);\n"
                                    : ", velo__err);\n"));
            continue;
        }
        if (pct == CT_SUM) {
            /* A sum (S4): its in-converter — the tag translated, the payload
             * through the variant's converter with the call's one map, an
             * unknown tag a latched INVALID_ARGUMENT that skips the body. */
            cx_push(cg, seq, cx_text(cg, "    velo_cgproto velo__a_"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq,
                    cx_export_helper_name(cg, "in", export_param_decl(cg, p)));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, "));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", &velo__iseen, velo__err);\n"));
            continue;
        }
        if (pct == CT_STRUCT) {
            const velo_ast_node_t *pdecl = export_param_decl(cg, p);
            cx_push(cg, seq, cx_text(cg, "    struct "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, pdecl->mod_id, pdecl,
                                 NULL, NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *velo__a_"));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, " = "));
            cx_push(cg, seq, cx_export_helper_name(cg, "in", pdecl));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, "));
            cx_push(cg, seq, id);
            cx_push(cg, seq, cx_text(cg, ", &velo__iseen, velo__err);\n"));
            continue;
        }
        cx_push(cg, seq, cx_text(cg, "    velo_cgstr velo__v_"));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, " = {"));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, ".bytes != NULL ? "));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, ".bytes : \"\", "));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, ".len};\n    velo_cgstr *velo__a_"));
        cx_push(cg, seq, id);
        cx_push(cg, seq,
                cx_text(cg, " = velo_cgstr_dup(velo__arena, &velo__v_"));
        cx_push(cg, seq, id);
        cx_push(cg, seq, cx_text(cg, ");\n"));
    }
    if (latch && !cg->native_has_fallible) {
        /* THE LATCH IS CONFINED TO THE COPIES in a unit with no fallible
         * operation. Its body was emitted WITHOUT fault edges — no statement
         * guard reads `*velo__err` — so a latch left bound across it would
         * turn a body OOM into a silent run on the empty `velo_cg_oom_*`
         * sentinels (a `while len(xs) < n: xs.append(..)` on the OOM list
         * never terminates — review probe) where the pre-S1 posture was a
         * loud `velo_cgalloc_die`. Rebinding NULL here keeps that posture for
         * the body and leaves the in-copy's OOM, already latched into
         * `velo__status`, to the guard below. */
        cx_push(cg, seq, cx_text(cg, "    velo_cgerr_bind(NULL);\n"));
    }
    const char *indent = "    ";
    if (has_byref_param) {
        /* THE BODY RUNS ONLY IF EVERY IN-COPY SUCCEEDED. An in-copy OOM
         * latches but returns the empty sentinel, and a body without fault
         * edges would run on it (measured: a 2^46-byte argument latched OOM,
         * the body printed, THEN the call reported OOM). A fallible body has
         * its own entry guard; this one is the wrapper's, for both. The same
         * guard is what turns a struct in-converter's INVALID_ARGUMENT (a bad
         * enum ordinal, a malformed string field) into a skipped body. */
        if (ret != CT_VOID) {
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, task->mod_id, rdecl,
                                 NULL, task_ret_type(task), (int)ret, NULL));
            cx_push(cg, seq, cx_textf(cg, "velo__r = %s;\n", ct_zero(ret)));
        }
        cx_push(cg, seq,
                cx_text(cg, "    if (velo__status == VELO_SUCCESS) {\n"));
        indent = "        ";
    }
    cx_push(cg, seq, cx_text(cg, indent));
    if (ret != CT_VOID) {
        /* The result local has the body's NATIVE type (a scalar, the internal
         * `velo_cgstr *`, or the internal `struct velo_user_S *`), spelled
         * through the same delegate lower_native_signature uses; the mirror is
         * what the wrapper RETURNS, after the out-copy. */
        if (!has_byref_param) {
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, task->mod_id, rdecl,
                                 NULL, task_ret_type(task), (int)ret, NULL));
        }
        cx_push(cg, seq, cx_text(cg, "velo__r = "));
    }
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, task->mod_id, task,
                         cg->user_prefix, NULL, 0, NULL));
    cx_push(cg, seq, cx_text(cg, "("));
    bool first = true;
    cx_push(cg, seq, cx_export_call_prefix(cg, &first));
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cg_ctype_t pct = param_ctype(cg, p);
        if (!first) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        first = false;
        if (export_ct_byref(pct)) {
            cx_push(cg, seq, cx_text(cg, "velo__a_"));
        } else if (pct == CT_ENUM) {
            /* The mirror enum and the internal enum are two C types with the
             * same values; the cast is the value-preserving translation. */
            cx_push(cg, seq, cx_text(cg, "(enum "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_enum_cname, 0,
                                 export_param_decl(cg, p), NULL, NULL, 0,
                                 NULL));
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
    }
    /* `first` still true means the emitted function takes no runtime prefix
     * and no velo parameters — lower_native_signature spells that `(void)`, so
     * the call site is a bare `()`. */
    cx_push(cg, seq, cx_text(cg, ");\n"));
    if (has_byref_param) {
        cx_push(cg, seq, cx_text(cg, "    }\n"));
    }
    if (cg->native_has_fallible) {
        /* UNBIND FIRST, and it is not hygiene: the latch is a STACK local of
         * this wrapper, so leaving the thread-local slot pointing at it would
         * leave a dangling pointer the next arena allocation on this thread
         * writes through. The infallible arms above bound NULL before the
         * body, so they have nothing to undo.
         *
         * THE ENTRY TASK'S run_fn HAS THE SAME OBLIGATION IN MODULE MODE, and
         * its latch does NOT simply live in the task struct and die with the
         * task. That holds for a driver's entry task, whose struct outlives
         * the thread; not for a module task, which its HOST frees the moment
         * the drive returns. emit_native_main_task therefore emits the matching
         * unbind at `velo__terminate:` under `module_mode &&
         * native_has_fallible` — see the comment there. */
        cx_push(cg, seq, cx_text(cg, "    velo_cgerr_bind(NULL);\n"));
    }
    if (latch) {
        if (ret == CT_STRING) {
            cx_push(cg, seq,
                    cx_text(cg, "    velo_export_str_t velo__o = "
                                "velo_export_str_empty();\n"));
        } else if (ret == CT_STRUCT) {
            cx_push(cg, seq, cx_text(cg, "    struct "));
            cx_push(cg, seq, cx_export_mirror_name(cg, rdecl));
            cx_push(cg, seq, cx_text(cg, " *velo__o = NULL;\n"));
        }
        cx_push(cg, seq,
                cx_text(cg, "    if (velo__status != VELO_SUCCESS) {\n"));
        if (cg->native_has_fallible) {
            cx_push(
                cg, seq,
                cx_text(cg,
                        "        const velo_cg_site_t *velo__s =\n"
                        "            velo_cg_fault_site(velo_cgsite_get());\n"
                        "        velo_export_err_set(velo__eout, "
                        "velo__status, velo__s->path,\n"
                        "                            velo__s->line, "
                        "velo__s->col);\n"));
        } else {
            /* No fault-site table in this unit (the body has no fallible
             * operation); the only latchable fault is the in-copy's OOM,
             * which has no source position. */
            cx_push(cg, seq,
                    cx_text(cg, "        velo_export_err_set(velo__eout, "
                                "velo__status, NULL, 0, 0);\n"));
        }
        if (ret != CT_VOID && !ret_byref) {
            cx_push(cg, seq,
                    cx_textf(cg, "        velo__r = %s;\n", ct_zero(ret)));
        }
        if (ret == CT_STRING) {
            /* THE OUT-COPY (rules 2 and 3), on the success arm ONLY: the
             * result's bytes are copied into the CALLER's arena with a NUL
             * appended (the internal representation does not promise one —
             * a literal aliases the C string, velo_cgstr_wrap a caller
             * buffer). A NULL result is the backend's None string and crosses
             * as the empty string. An OOM here is the call's fault, reported
             * position-lessly, with the caller's arena rewound to its
             * pre-copy mark so nothing of a partial result is left in it. */
            cx_push(cg, seq,
                    cx_text(cg, "    } else {\n"
                                "        velo_arena_mark_t velo__omark =\n"
                                "            velo_arena_mark(&velo__out->"
                                "velo__arena);\n"
                                "        if (!velo_export_str_copy(\n"
                                "                velo__out, velo__r != NULL ? "
                                "velo__r->velo__bytes : \"\",\n"
                                "                velo__r != NULL ? "
                                "velo__r->velo__len : 0, &velo__o)) {\n"
                                "            velo_arena_rewind(&velo__out->"
                                "velo__arena, velo__omark);\n"
                                "            velo_export_err_set(velo__eout,\n"
                                "                                "
                                "VELO_ERROR_OUT_OF_MEMORY, NULL, 0, 0);\n"
                                "        }\n"));
        } else if (ret == CT_STRUCT) {
            /* THE STRUCT OUT-COPY (rules 2 and 3), success arm only: the
             * generated out-converter walks the result into the CALLER's
             * arena with a fresh src->copy map (in the library arena, rewound
             * below). Its allocations go through velo_cgalloc, so the latch
             * is bound to a SEPARATE status for the duration — the body's
             * latch was unbound above and must stay so — and any OOM, in the
             * struct allocations or a string field's velo_export_str_copy, is
             * one fault: the caller's arena rewound to its pre-copy mark, a
             * NULL result, VELO_ERROR_OUT_OF_MEMORY reported position-lessly.
             * A NULL internal result is a velo None and crosses as NULL. */
            cx_push(cg, seq,
                    cx_text(cg, "    } else {\n"
                                "        velo_arena_mark_t velo__omark =\n"
                                "            velo_arena_mark(&velo__out->"
                                "velo__arena);\n"
                                "        velo_error_code_t velo__ostatus = "
                                "VELO_SUCCESS;\n"
                                "        velo_cgerr_bind(&velo__ostatus);\n"
                                "        velo_cgptrmap velo__oseen = {(const "
                                "void **)0, (void **)0, 0, 0};\n"
                                "        velo__o = "));
            cx_push(cg, seq, cx_export_helper_name(cg, "out", rdecl));
            cx_push(cg, seq,
                    cx_text(cg, "(velo__out, velo__arena, velo__r, "
                                "&velo__oseen,\n"
                                "                            &velo__ostatus);\n"
                                "        velo_cgerr_bind(NULL);\n"
                                "        if (velo__ostatus != VELO_SUCCESS) {\n"
                                "            velo_arena_rewind(&velo__out->"
                                "velo__arena, velo__omark);\n"
                                "            velo__o = NULL;\n"
                                "            velo_export_err_set(velo__eout,\n"
                                "                                "
                                "VELO_ERROR_OUT_OF_MEMORY, NULL, 0, 0);\n"
                                "        }\n"));
        } else if (ret == CT_SUM) {
            /* THE SUM OUT-COPY (S4): the struct arm's shape with the sum
             * converter (the tag translated, the payload through the
             * variant's converter with a fresh map), and on a latched status
             * the arena rewound and the zero `{NONE, {NULL}}` (the `velo__o`
             * declared at the top, re-zeroed) returned. The LATCHED code is
             * reported, not a literal OOM (review finding): the sum
             * converter's `default:` latches INVALID_ARGUMENT for a drift
             * between the checker's variant set and the unit's switch, and
             * that must reach the host as what it is. */
            cx_push(cg, seq,
                    cx_text(cg, "    } else {\n"
                                "        velo_arena_mark_t velo__omark =\n"
                                "            velo_arena_mark(&velo__out->"
                                "velo__arena);\n"
                                "        velo_error_code_t velo__ostatus = "
                                "VELO_SUCCESS;\n"
                                "        velo_cgerr_bind(&velo__ostatus);\n"
                                "        velo_cgptrmap velo__oseen = {(const "
                                "void **)0, (void **)0, 0, 0};\n"
                                "        velo__o = "));
            cx_push(cg, seq, cx_export_helper_name(cg, "out", rdecl));
            cx_push(cg, seq,
                    cx_text(cg, "(velo__out, velo__arena, velo__r, "
                                "&velo__oseen,\n"
                                "                            &velo__ostatus);\n"
                                "        velo_cgerr_bind(NULL);\n"
                                "        if (velo__ostatus != VELO_SUCCESS) {\n"
                                "            velo_arena_rewind(&velo__out->"
                                "velo__arena, velo__omark);\n"
                                "            velo__o.tag = "));
            cx_push(cg, seq, cx_export_sum_tag_const(cg, rdecl, NULL));
            cx_push(cg, seq, cx_text(cg, ";\n            velo__o.as."));
            cx_push(cg, seq,
                    cx_ident(cg, rdecl->items.items[0]->text,
                             rdecl->items.items[0]->text_len));
            cx_push(cg, seq,
                    cx_text(cg, " = NULL;\n"
                                "            velo_export_err_set(velo__eout, "
                                "velo__ostatus, NULL, 0, 0);\n"
                                "        }\n"));
        } else if (ret == CT_LIST_I64) {
            /* THE LIST OUT-COPY (S3): the struct arm's shape with the list
             * converter — its own latch, the `items` array and every element
             * into the caller's arena, a map only when the elements are
             * structs (or sums, S4), and on OOM the arena rewound and the zero
             * `{NULL, 0}` (the `velo__o` declared at the top, re-zeroed)
             * returned. */
            cx_push(cg, seq,
                    cx_text(cg, "    } else {\n"
                                "        velo_arena_mark_t velo__omark =\n"
                                "            velo_arena_mark(&velo__out->"
                                "velo__arena);\n"
                                "        velo_error_code_t velo__ostatus = "
                                "VELO_SUCCESS;\n"
                                "        velo_cgerr_bind(&velo__ostatus);\n"));
            if (export_elem_mapped(&relem)) {
                cx_push(cg, seq,
                        cx_text(cg, "        velo_cgptrmap velo__oseen = "
                                    "{(const void **)0, (void **)0, 0, 0};\n"));
            }
            cx_push(cg, seq, cx_text(cg, "        velo__o = "));
            cx_push(cg, seq, cx_export_list_helper_name(cg, "out", &relem));
            cx_push(
                cg, seq,
                cx_text(cg, export_elem_mapped(&relem)
                                ? "(velo__out, velo__arena, velo__r, "
                                  "&velo__oseen,\n"
                                  "                            "
                                  "&velo__ostatus);\n"
                                : "(velo__out, velo__r, &velo__ostatus);\n"));
            cx_push(cg, seq,
                    cx_text(cg, "        velo_cgerr_bind(NULL);\n"
                                "        if (velo__ostatus != VELO_SUCCESS) {\n"
                                "            velo_arena_rewind(&velo__out->"
                                "velo__arena, velo__omark);\n"
                                "            velo__o.items = NULL;\n"
                                "            velo__o.len = 0;\n"
                                "            velo_export_err_set(velo__eout,\n"
                                "                                "
                                "VELO_ERROR_OUT_OF_MEMORY, NULL, 0, 0);\n"
                                "        }\n"));
        }
        cx_push(cg, seq, cx_text(cg, "    }\n"));
    }
    if (native_uses_arena(cg)) {
        /* Everything the call built dies here — the in-copies, the body's
         * allocations, and the result's INTERNAL form. Safe because a scalar
         * crosses by value and a by-reference result has already been copied
         * OUT into the caller's arena above (cgexport.h rule 4). */
        cx_push(
            cg, seq,
            cx_text(cg, "    velo_arena_rewind(velo__arena, velo__mark);\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    velo__lib.velo__busy = false;\n"));
    if (ret_byref) {
        cx_push(cg, seq, cx_text(cg, "    return velo__o;\n"));
    } else if (ret == CT_ENUM) {
        cx_push(cg, seq, cx_text(cg, "    return (enum "));
        cx_push(cg, seq, cx_export_mirror_name(cg, rdecl));
        cx_push(cg, seq, cx_text(cg, ")velo__r;\n"));
    } else if (ret != CT_VOID) {
        cx_push(cg, seq, cx_text(cg, "    return velo__r;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "}\n\n"));
    cx_write(cg, seq);
}

/* The generated header — THE ABI. Written by swapping cg->out to the header
 * stream for the duration, so every declaration goes through the SAME
 * cx_export_params / cx_export_cname / emit_doc_comment the definitions do, and
 * the type mirrors through the same field walk the unit's converters use. A
 * second, header-only formatter is the drift this whole surface is arranged to
 * prevent, and it would drift silently: a mismatched declaration compiles on
 * both sides and miscalls at run time. */
void
emit_export_header(cg_t *cg, const export_types_t *et)
{
    FILE *saved = cg->out;
    cg->out = cg->lib_hdr;
    /* The include guard is the prefix upper-cased — the C convention, and the
     * prefix is already a valid identifier (main_emit.c refuses a source path
     * whose stem is not), so this is a case fold and nothing else. */
    char guard[VELO_LANG_CODEGEN_LIB_PREFIX_MAX];
    size_t glen = strlen(cg->lib_prefix);
    if (glen >= sizeof guard) {
        glen = sizeof guard - 1;
    }
    for (size_t i = 0; i < glen; i++) {
        unsigned char c = (unsigned char)cg->lib_prefix[i];
        guard[i] = (char)(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
    }
    guard[glen] = '\0';
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_source_license(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "/* Generated from %s.velo by the C backend "
                     "(velo --emit-lib). Do not edit. */\n"
                     "#ifndef VELO_EXPORT_%s_H\n"
                     "#define VELO_EXPORT_%s_H\n\n"
                     "#include <stdbool.h>\n"
                     "#include <stdint.h>\n\n"
                     "#include \"velo/lang/cgexport.h\"\n\n"
                     "/* Every function below takes a trailing "
                     "velo_export_err_t out-parameter.\n"
                     " * On return, `code == VELO_SUCCESS` means the call ran "
                     "and the returned\n"
                     " * value is its result; anything else means it FAULTED, "
                     "the return value\n"
                     " * is that type's zero, and `path`/`line`/`col` say "
                     "where (line 0 = the\n"
                     " * emitter recorded no position). The pointer may be "
                     "NULL, and then a\n"
                     " * fault is indistinguishable from a zero result — pass "
                     "one. */\n\n"
                     "#ifdef __cplusplus\n"
                     "extern \"C\" {\n"
                     "#endif\n\n",
                     cg->lib_prefix, guard, guard));
    bool any_byref = false;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (is_export_task(d) && export_sig_has_byref(cg, d)) {
            any_byref = true;
        }
    }
    if (any_byref) {
        /* The ownership contract, stated ONCE here as the fault contract is,
         * and in full in cgexport.h (the one copy every generated library
         * shares). A header with no by-reference export says nothing about
         * arenas, so a scalar-only library reads exactly as before. */
        cx_push(cg, seq,
                cx_text(cg,
                        "/* A function whose FIRST parameter is a "
                        "velo_export_arena_t * takes or returns a\n"
                        " * BY-REFERENCE value (a velo str/bytes crosses as "
                        "velo_export_str_t, a struct as a\n"
                        " * pointer to its mirror below, a List[T] as its "
                        "`struct <stem>_List_<T>` mirror by\n"
                        " * value). Its\n"
                        " * arguments are borrowed for the call and "
                        "deep-copied — free yours as soon\n"
                        " * as it returns. A by-reference result is "
                        "deep-copied into THAT arena, NUL-terminated,\n"
                        " * valid until velo_export_arena_reset/_destroy on "
                        "it (not merely until the\n"
                        " * next call), and aliases neither library nor "
                        "argument memory. On a fault\n"
                        " * the result is the type's zero ({\"\", 0}; NULL "
                        "for a struct; {NULL, 0} for a list; 0 for an enum) "
                        "and nothing was left in your\n"
                        " * arena. A NULL arena is VELO_ERROR_INVALID_ARGUMENT."
                        " The full contract:\n"
                        " * velo/lang/cgexport.h, \"THE OWNERSHIP "
                        "CONTRACT\". */\n\n"));
        if (export_types_any_sum(cg, et)) {
            /* The sum's zero (S4), stated only when a sum is reached — a
             * sum-free header stays byte-identical to S3's. */
            cx_push(cg, seq,
                    cx_text(cg, "/* A velo sum crosses by value as its "
                                "`struct <stem>_X` mirror below; on a fault "
                                "it is\n"
                                " * {<stem>_X_NONE, {NULL}}, the same zero a "
                                "None value has. */\n\n"));
        }
    }
    cx_write(cg, seq);
    if (export_types_any(et)) {
        /* The mirrors BEFORE the prototypes that name them, and after the
         * contract paragraph they extend; the shape tables (S5) after the
         * mirrors they describe. */
        emit_export_mirrors(cg, et);
        emit_export_shape_decls(cg, et);
    }
    cx_node_t *boot = cx_seq(cg);
    cx_push(cg, boot,
            cx_textf(cg,
                     "/* Bring the library up: create the arena and pools the\n"
                     " * generated code allocates from. Idempotent, and it "
                     "must be called\n"
                     " * before any function below — one that is not returns "
                     "a zero value\n"
                     " * with VELO_ERROR_INVALID_ARGUMENT on its error "
                     "out-parameter.\n"
                     " *\n"
                     " * NOT THREAD-SAFE: there is one library context, so "
                     "one host thread\n"
                     " * calls these at a time, and a RE-ENTRANT call (one "
                     "made while another\n"
                     " * exported function of this library is still running, "
                     "e.g. from a C\n"
                     " * callback the body reached) is refused with the same "
                     "error rather\n"
                     " * than left undefined — and %s_fini called from such a "
                     "callback\n"
                     " * returns without tearing anything down. It does NOT "
                     "create or touch a velo engine,\n"
                     " * so it is safe to call from a host that already runs "
                     "one. */\n"
                     "bool %s_init(void);\n\n"
                     "/* Release everything %s_init created. Idempotent; "
                     "calling an\n"
                     " * exported function after it is the "
                     "not-initialised error again. */\n"
                     "void %s_fini(void);\n\n",
                     cg->lib_prefix, cg->lib_prefix, cg->lib_prefix,
                     cg->lib_prefix));
    cx_write(cg, boot);

    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (!is_export_task(d)) {
            continue;
        }
        cg_ctype_t ret = task_ret_ctype(cg, d);
        emit_doc_comment(cg, d->doc, d->doc_len);
        cx_node_t *row = cx_seq(cg);
        cx_push(cg, row,
                cx_export_mirror_type(cg, d, ret, export_ret_decl(cg, d),
                                      task_ret_type(d), false));
        cx_push(cg, row, cx_text(cg, cx_export_type_sep(ret)));
        cx_push(cg, row, cx_export_cname(cg, d));
        cx_push(cg, row, cx_export_params(cg, d));
        cx_push(cg, row, cx_text(cg, ";\n\n"));
        cx_write(cg, row);
    }

    cx_node_t *tail = cx_seq(cg);
    cx_push(cg, tail,
            cx_textf(cg,
                     "#ifdef __cplusplus\n"
                     "}\n"
                     "#endif\n\n"
                     "#endif /* VELO_EXPORT_%s_H */\n",
                     guard));
    cx_write(cg, tail);
    cg->out = saved;
}
