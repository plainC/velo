/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_csv.c
 * @brief Checker: `@derive[csv]` on a struct (a row) or an enum (a cell), and
 *        its call sites `T.from_csv(row, cols)`, `csv.bind[T](r, ...)`,
 *        `csv.decode_rows[T](r, ...)`, `csv.decode[T](text, ...)`,
 *        `csv.header[T]()` and `csv.encode(xs)` (docs/csv-design.md 3.4).
 *
 * A derived struct gets these hidden tasks, plus one per defaulted field:
 *
 *     task <T>___I___csvfrom<mod>(row, cols, reader=None) -> T
 *                                     ! csv.CsvError  `T.from_csv`
 *     task <T>___I___csvheader<mod>() -> List[str]    `csv.header[T]`
 *     task <T>___I___csvbind<mod>(mut r, *, header=True, strict=False)
 *                                                     `csv.bind[T]`
 *     task <T>___I___csvbindsock<mod>(mut r, ...)     `csv.bind[T]` over a
 *                                                     SocketReader
 *     task <T>___I___csvfromsock<mod>(row, cols, r)   `T.from_csv` over a
 *                                                     SocketReader
 *     task <T>___I___csvrows<mod>(mut r, *, header=True, strict=False)
 *                                                     `csv.decode_rows[T]`
 *     task <T>___I___csvdecode<mod>(text, *, dialect=, file="", header=True,
 *                                   strict=False)    `csv.decode[T]`
 *     task <T>___I___csvenc<mod>(xs, *, dialect=, header=True)
 *                                                     `csv.encode`
 *     task <T>___I___csvcells<mod>(x, dialect)        a value's cells
 *     task <T>___I___csvdef<k><mod>() -> <field type>  field k's default,
 *                                      evaluated only for a missing column or
 *                                      an empty non-str cell
 *
 * and the method `to_csv(self, *, dialect=) -> List[str]`. A
 * derived enum gets `<E>___I___csvcell<mod>(s, cols, r, k)` (a cell naming a
 * member) and `<E>___I___csvtext<mod>(v)` (its text). CSV is flat: a field is
 * a cell (a scalar, a char, a derived enum, or one of them `| None`); a
 * struct, a container or a sum is refused here.
 *
 * The bodies are written as velo source through the shared template
 * (typecheck_derive_tpl.h) and call csv's private `_dc_*` tasks: that is
 * their contract with csv.velo. The type's module must import csv.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_derive_tpl.h"
#include "velo/lang/typecheck_internal.h"

/* Whether struct or enum @p d carries `@derive[csv]`. */
static bool
cd_derives(const velo_ast_node_t *d)
{
    return dtpl_derives(d, VELO_LANG_META_DERIVE_CSV);
}

/* The minted names, one spelling per role: the mint and every caller read
 * these. */
static const char *
cd_from_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvfrom");
}

static const char *
cd_header_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvheader");
}

static const char *
cd_bind_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvbind");
}

/* `T.from_csv(row, cols, r)` over a SocketReader: positions from its
 * reader. */
static const char *
cd_fromsock_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvfromsock");
}

/* `csv.bind[T]` over a SocketReader: its header read parks. */
static const char *
cd_bindsock_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvbindsock");
}

static const char *
cd_rows_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvrows");
}

static const char *
cd_decode_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvdecode");
}

static const char *
cd_enc_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvenc");
}

static const char *
cd_cells_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "csvcells");
}

static const char *
cd_cell_lex(tc_t *tc, const velo_ast_node_t *ed)
{
    return derived_task_lex(tc, ed, "csvcell");
}

static const char *
cd_text_lex(tc_t *tc, const velo_ast_node_t *ed)
{
    return derived_task_lex(tc, ed, "csvtext");
}

static const char *
cd_def_lex(tc_t *tc, const velo_ast_node_t *sd, size_t field)
{
    char role[32];
    (void)snprintf(role, sizeof role, "csvdef%zu", field);
    return derived_task_lex(tc, sd, role);
}

/* The cell type of field type @p t (annotated @p ann) with any `| None`
 * taken off, or NULL when the field is not a cell; @p *optional says whether
 * it was `| None`. */
static const type_t *
cd_cell(const type_t *t, const velo_ast_node_t *ann, bool *optional)
{
    *optional = false;
    if (ann == NULL) {
        return NULL;
    }
    if (ann->kind == VELO_AST_OPTIONAL_TYPE) {
        *optional = true;
        if (t->kind == TY_OPTIONAL) {
            t = t->elem;
        }
        ann = ann->a;
        if (t == NULL || ann == NULL) {
            return NULL;
        }
    }
    if (t->refine != NULL || ann->kind != VELO_AST_TYPE) {
        return NULL;
    }
    switch (t->kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING:
    case TY_CHAR:
        return t;
    case TY_ENUM:
        return cd_derives(t->sdecl) ? t : NULL;
    default:
        return NULL;
    }
}

/* What a cell of kind @p t expects, for an empty cell's error. */
static const char *
cd_what(const type_t *t)
{
    switch (t->kind) {
    case TY_INT:
        return "an integer";
    case TY_FLOAT:
        return "a number";
    case TY_BOOL:
        return "true or false";
    case TY_CHAR:
        return "one character";
    default:
        return "a member";
    }
}

/* ---- the decoder -------------------------------------------------------- */

/* `cqf<i> = <what a missing column or an empty cell means>` for field @p f
 * (index @p i), at @p depth: the default, None, or an error: an empty cell's
 * of cell type @p ct, or with @p ct NULL a missing column's. */
static void
cd_put_fallback(dtpl_t *j, const velo_ast_node_t *f, size_t i, int ph_def,
                bool optional, int depth, const type_t *ct)
{
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_indent(j, depth);
    if (f->b != NULL) {
        dtpl_put(j, "cqf%zu = " DTPL_PH "%d()\n", i, ph_def);
    } else if (optional) {
        dtpl_put(j, "cqf%zu = None\n", i);
    } else if (ct == NULL) {
        dtpl_put(j, "fail %.*s._dc_missing(cols, reader, \"%.*s\")\n", ql, Q,
                 (int)f->text_len, f->text);
    } else if (ct->kind == TY_ENUM) {
        dtpl_put(j,
                 "fail %.*s._dc_empty(cols, reader, cqk%zu, \"a member of "
                 "%.*s\")\n",
                 ql, Q, i, (int)ct->sdecl->text_len, ct->sdecl->text);
    } else {
        dtpl_put(j, "fail %.*s._dc_empty(cols, reader, cqk%zu, \"%s\")\n", ql,
                 Q, i, cd_what(ct));
    }
}

/* The statements that decode field @p i (cell type @p ct) of the row: its
 * column, then its text, then the cell's value. */
static void
cd_write_field(dtpl_t *j, const velo_ast_node_t *f, size_t i, const type_t *ct,
               bool optional, int ph_def)
{
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j, "    mut cqf%zu: ", i);
    dtpl_type(j, f->a);
    dtpl_put(j, "\n");
    dtpl_put(j, "    cqk%zu: int = %.*s._dc_col(cols, %zu)\n", i, ql, Q, i);
    dtpl_put(j, "    if cqk%zu < 0:\n", i);
    cd_put_fallback(j, f, i, ph_def, optional, 2, NULL);
    dtpl_put(j, "    else:\n");
    dtpl_put(j, "        cqs%zu: str = %.*s._dc_text(row, cqk%zu)\n", i, ql, Q,
             i);
    if (ct->kind == TY_STRING) {
        dtpl_put(j, "        cqf%zu = cqs%zu\n", i, i);
        return;
    }
    dtpl_put(j, "        if cqs%zu == \"\":\n", i);
    cd_put_fallback(j, f, i, ph_def, optional, 3, ct);
    dtpl_put(j, "        else:\n");
    if (ct->kind == TY_ENUM) {
        int ph = dtpl_ph(j, cd_cell_lex(j->tc, ct->sdecl));
        dtpl_put(j,
                 "            cqf%zu = " DTPL_PH
                 "%d(cqs%zu, cols, reader, cqk%zu) !\n",
                 i, ph, i, i);
        return;
    }
    const char *fn = ct->kind == TY_INT     ? "int"
                     : ct->kind == TY_FLOAT ? "float"
                     : ct->kind == TY_BOOL  ? "bool"
                                            : "char";
    dtpl_put(
        j, "            cqf%zu = %.*s._dc_%s(cols, reader, cqk%zu, cqs%zu) !\n",
        i, ql, Q, fn, i, i);
}

/* `T.from_csv(row, cols)`: the row's width checked, each field decoded,
 * then construct. */
static void
cd_write_from_task(dtpl_t *j, int ph_from, const int *ph_def, size_t n_def)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int sl = (int)sd->text_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(row: List[str], cols: %.*s.Columns, reader: "
             "%.*s.CsvReader | None = None) -> %.*s ! %.*s.CsvError:\n",
             ph_from, ql, Q, ql, Q, sl, sd->text, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[csv]: `%.*s.from_csv`.\"\"\"\n",
             sl, sd->text);
    const char *id = cd_from_lex(j->tc, sd);
    if (id == NULL) {
        j->oom = true;
        return;
    }
    dtpl_put(j, "    %.*s._dc_check(cols, row, \"%.*s\", \"%s\", reader) !\n",
             ql, Q, sl, sd->text, id);
    for (size_t i = 0; i < sd->items.count && i < n_def && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        type_t ft = tc_field_type(j->tc, f);
        bool optional = false;
        const type_t *ct = cd_cell(&ft, f->a, &optional);
        if (ct == NULL) {
            j->oom = true; /* unreachable: synthesize_csv_struct vetted it */
            return;
        }
        cd_write_field(j, f, i, ct, optional, ph_def[i]);
    }
    dtpl_put(j, "    return %.*s(", sl, sd->text);
    for (size_t i = 0; i < sd->items.count; i++) {
        dtpl_put(j, "%scqf%zu", i == 0 ? "" : ", ", i);
    }
    dtpl_put(j, ")\n\n\n");
}

/* One task per defaulted field of the struct: its declared default, built
 * only when the field's column is missing or its non-str cell empty. */
static void
cd_write_def_tasks(dtpl_t *j, const int *ph_def, size_t n_def)
{
    const velo_ast_node_t *sd = j->decl;
    for (size_t i = 0; i < sd->items.count && i < n_def && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        if (f->b == NULL) {
            continue;
        }
        int ex = dtpl_expr(j, f->b);
        dtpl_put(j, "task " DTPL_PH "%d() -> ", ph_def[i]);
        dtpl_type(j, f->a);
        dtpl_put(j,
                 ":\n    \"\"\"Derived by @derive[csv]: the default of "
                 "'%.*s'.\"\"\"\n    return " DTPL_EX "%d\n\n\n",
                 (int)f->text_len, f->text, ex);
    }
}

/* The field names, as a `List[str]` literal. */
static void
cd_put_names(dtpl_t *j)
{
    const velo_ast_node_t *sd = j->decl;
    dtpl_put(j, "[");
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        dtpl_put(j, "%s\"%.*s\"", i == 0 ? "" : ", ", (int)f->text_len,
                 f->text);
    }
    dtpl_put(j, sd->items.count == 0 ? "\"\"][0:0]" : "]");
}

/* `cqc = csv._dc_columns(<reader>, cqh, ...) !`: the header @p hdr names
 * matched to the fields, each required unless defaulted or `| None`. */
static void
cd_put_columns(dtpl_t *j, const char *reader)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const char *id = cd_from_lex(j->tc, sd);
    if (id == NULL) {
        j->oom = true;
        return;
    }
    dtpl_put(j,
             "    cqc: %.*s.Columns = %.*s._dc_columns(%s, cqh, \"%.*s\", "
             "\"%s\", ",
             ql, Q, ql, Q, reader, (int)sd->text_len, sd->text, id);
    cd_put_names(j);
    dtpl_put(j, ", [");
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        const bool required =
            f->b == NULL &&
            (f->a == NULL || f->a->kind != VELO_AST_OPTIONAL_TYPE);
        dtpl_put(j, "%s%s", i == 0 ? "" : ", ", required ? "True" : "False");
    }
    dtpl_put(j, "%s, header, strict) !\n",
             sd->items.count == 0 ? "False][0:0]" : "]");
}

/* The doors over a reader or a text: `header`, `bind`, `decode_rows`,
 * `decode`. */
static void
cd_write_doors(dtpl_t *j, int ph_from, int ph_fromsock, int ph_header,
               int ph_bind, int ph_bindsock, int ph_rows, int ph_decode)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int sl = (int)sd->text_len;
    dtpl_put(j, "task " DTPL_PH "%d() -> List[str]:\n", ph_header);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[csv]: `csv.header[%.*s]`.\"\"\"\n",
             sl, sd->text);
    dtpl_put(j, "    return ");
    cd_put_names(j);
    dtpl_put(j, "\n\n\n");

    dtpl_put(j,
             "task " DTPL_PH "%d(mut r: %.*s.CsvReader, *, header: bool = "
             "True, strict: bool = False) -> %.*s.Columns ! %.*s.CsvError | "
             "IoError:\n",
             ph_bind, ql, Q, ql, Q, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[csv]: `csv.bind[%.*s]`.\"\"\"\n",
             sl, sd->text);
    dtpl_put(j, "    cqh: List[str] | None = %.*s._dc_header(r, header) !\n",
             ql, Q);
    cd_put_columns(j, "r");
    dtpl_put(j, "    return cqc\n\n\n");

    dtpl_put(j,
             "task " DTPL_PH "%d(mut r: %.*s.SocketReader, *, header: bool = "
             "True, strict: bool = False) -> %.*s.Columns ! %.*s.CsvError | "
             "IoError:\n",
             ph_bindsock, ql, Q, ql, Q, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[csv]: `csv.bind[%.*s]`.\"\"\"\n",
             sl, sd->text);
    dtpl_put(j,
             "    cqh: List[str] | None = %.*s._dc_header_sock(r, header) !\n",
             ql, Q);
    dtpl_put(j, "    cqsr: %.*s.CsvReader = %.*s._dc_sock_cursor(r)\n", ql, Q,
             ql, Q);
    cd_put_columns(j, "cqsr");
    dtpl_put(j, "    return cqc\n\n\n");

    dtpl_put(j,
             "task " DTPL_PH "%d(row: List[str], cols: %.*s.Columns, reader: "
             "%.*s.SocketReader) -> %.*s ! %.*s.CsvError:\n",
             ph_fromsock, ql, Q, ql, Q, sl, sd->text, ql, Q);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[csv]: `%.*s.from_csv` over a "
             "SocketReader.\"\"\"\n",
             sl, sd->text);
    dtpl_put(j,
             "    return " DTPL_PH
             "%d(row, cols, %.*s._dc_sock_cursor(reader)) "
             "!\n\n\n",
             ph_from, ql, Q);

    dtpl_put(j,
             "task " DTPL_PH "%d(mut r: %.*s.CsvReader, *, header: bool = "
             "True, strict: bool = False) -> yields %.*s ! %.*s.CsvError | "
             "IoError:\n",
             ph_rows, ql, Q, sl, sd->text, ql, Q);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[csv]: "
             "`csv.decode_rows[%.*s]`.\"\"\"\n",
             sl, sd->text);
    dtpl_put(j, "    cqh: List[str] | None = %.*s._dc_header(r, header) !\n",
             ql, Q);
    cd_put_columns(j, "r");
    dtpl_put(j, "    while True:\n");
    dtpl_put(j, "        cqrow: List[str] | None = r.next() !\n");
    dtpl_put(j, "        if cqrow is None:\n");
    dtpl_put(j, "            return\n");
    dtpl_put(j, "        if len(cqrow) > 0:\n");
    dtpl_put(j, "            cqx: %.*s = " DTPL_PH "%d(cqrow, cqc, r) !\n", sl,
             sd->text, ph_from);
    dtpl_put(j, "            yield cqx\n\n\n");

    dtpl_put(j,
             "task " DTPL_PH "%d(text: str, *, dialect: %.*s.Dialect = "
             "%.*s.Dialect(), file: str = \"\", header: bool = True, strict: "
             "bool = False) -> List[%.*s] ! %.*s.CsvError:\n",
             ph_decode, ql, Q, ql, Q, sl, sd->text, ql, Q);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[csv]: `csv.decode[%.*s]`.\"\"\"\n",
             sl, sd->text);
    dtpl_put(j,
             "    mut cqr: %.*s.CsvReader = %.*s.reader(text, "
             "dialect=%.*s._dc_dialect(dialect), file=file)\n",
             ql, Q, ql, Q, ql, Q);
    dtpl_put(
        j, "    cqh: List[str] | None = %.*s._dc_header_text(cqr, header) !\n",
        ql, Q);
    cd_put_columns(j, "cqr");
    dtpl_put(j, "    mut cqout: List[%.*s] = []\n", sl, sd->text);
    dtpl_put(j, "    while True:\n");
    dtpl_put(j, "        cqrow: List[str] | None = %.*s._dc_next_text(cqr) !\n",
             ql, Q);
    dtpl_put(j, "        if cqrow is None:\n");
    dtpl_put(j, "            return cqout\n");
    dtpl_put(j, "        if len(cqrow) > 0:\n");
    dtpl_put(j, "            cqx: %.*s = " DTPL_PH "%d(cqrow, cqc, cqr) !\n",
             sl, sd->text, ph_from);
    dtpl_put(j, "            cqout.append(cqx)\n\n\n");
}

/* ---- the encoder -------------------------------------------------------- */

/* The text of cell @p s (cell type @p ct, not None) as an expression. */
static void
cd_put_text(dtpl_t *j, const type_t *ct, const char *s)
{
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    switch (ct->kind) {
    case TY_INT:
    case TY_CHAR:
        dtpl_put(j, "str(%s)", s);
        return;
    case TY_FLOAT:
        dtpl_put(j, "%.*s._dc_ftext(%s, dialect)", ql, Q, s);
        return;
    case TY_BOOL:
        dtpl_put(j, "%.*s._dc_btext(%s)", ql, Q, s);
        return;
    case TY_STRING:
        dtpl_put(j, "%s", s);
        return;
    default: {
        int ph = dtpl_ph(j, cd_text_lex(j->tc, ct->sdecl));
        dtpl_put(j, DTPL_PH "%d(%s)", ph, s);
        return;
    }
    }
}

/* The cells of a struct value `x` as `dialect` writes them (its
 * decimal_char): one cell per field, None as "". */
static void
cd_write_cells_task(dtpl_t *j, int ph_cells)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(x: %.*s, dialect: %.*s.Dialect) -> "
             "List[str]:\n",
             ph_cells, (int)sd->text_len, sd->text, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[csv]: a value's cells.\"\"\"\n");
    dtpl_put(j, "    mut cqout: List[str] = []\n");
    for (size_t i = 0; i < sd->items.count && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        type_t ft = tc_field_type(j->tc, f);
        bool optional = false;
        const type_t *ct = cd_cell(&ft, f->a, &optional);
        char *sn = dtpl_field_expr(j, "x", f);
        if (sn == NULL || ct == NULL) {
            free(sn);
            j->oom = true;
            return;
        }
        if (!optional) {
            dtpl_put(j, "    cqout.append(");
            cd_put_text(j, ct, sn);
            dtpl_put(j, ")\n");
        } else {
            /* bound to a local: only a local's None test narrows */
            dtpl_put(j, "    cqv%zu = %s\n", i, sn);
            dtpl_put(j, "    if cqv%zu is None:\n", i);
            dtpl_put(j, "        cqout.append(\"\")\n");
            dtpl_put(j, "    else:\n");
            char vn[32];
            (void)snprintf(vn, sizeof vn, "cqv%zu", i);
            dtpl_put(j, "        cqout.append(");
            cd_put_text(j, ct, vn);
            dtpl_put(j, ")\n");
        }
        free(sn);
    }
    dtpl_put(j, "    return cqout\n\n\n");
}

/* `to_csv` of a struct, inside a `struct <T>:` wrapper the graft unwraps:
 * its cells as `dialect` writes them (its `decimal_char`). */
static void
cd_write_to_csv(dtpl_t *j, int ph_cells)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j, "struct %.*s:\n", (int)sd->text_len, sd->text);
    dtpl_put(j,
             "    def to_csv(self, *, dialect: %.*s.Dialect = "
             "%.*s.Dialect()) -> List[str]:\n",
             ql, Q, ql, Q);
    dtpl_put(j,
             "        \"\"\"Derived by @derive[csv]: this value as one row's "
             "cells.\"\"\"\n");
    dtpl_put(j, "        %.*s._dc_writable(dialect)\n", ql, Q);
    dtpl_put(j, "        return " DTPL_PH "%d(self, dialect)\n", ph_cells);
}

/* `csv.encode(xs)`: the header row (unless `header=False`), then each
 * value's row. */
static void
cd_write_enc_task(dtpl_t *j, int ph_enc, int ph_header, int ph_cells)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int sl = (int)sd->text_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(xs: List[%.*s], *, dialect: %.*s.Dialect = "
             "%.*s.Dialect(), header: bool = True) -> str:\n",
             ph_enc, sl, sd->text, ql, Q, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[csv]: `csv.encode`.\"\"\"\n");
    dtpl_put(j, "    %.*s._dc_writable(dialect)\n", ql, Q);
    dtpl_put(j, "    mut cqp: List[str] = []\n");
    dtpl_put(j, "    if header:\n");
    dtpl_put(j,
             "        cqp.append(%.*s._format(" DTPL_PH
             "%d(), dialect, False))\n",
             ql, Q, ph_header);
    dtpl_put(j, "    for cqx in xs:\n");
    dtpl_put(j, "        if cqx == None:\n");
    dtpl_put(j, "            fault(\"csv.encode(): None has no CSV form\")\n");
    dtpl_put(j,
             "        cqp.append(%.*s._format(" DTPL_PH
             "%d(cqx, dialect), dialect, False))\n",
             ql, Q, ph_cells);
    dtpl_put(j, "    return \"\".join(cqp)\n\n\n");
}

/* The two tasks of a derived enum: a cell naming a member, and a member's
 * text (dtpl_member_text, as `@derive[json]` reads it). */
static void
cd_write_enum_tasks(dtpl_t *j, int ph_cell, int ph_text)
{
    const velo_ast_node_t *ed = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int el = (int)ed->text_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(s: str, cols: %.*s.Columns, r: %.*s.CsvReader "
             "| None, k: int) -> %.*s ! %.*s.CsvError:\n",
             ph_cell, ql, Q, ql, Q, el, ed->text, ql, Q);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[csv]: a cell naming a member of "
             "%.*s.\"\"\"\n",
             el, ed->text);
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "    if s == ");
        dtpl_member_text(j, m);
        dtpl_put(j, ":\n");
        dtpl_put(j, "        return %.*s.%.*s\n", el, ed->text,
                 (int)m->text_len, m->text);
    }
    dtpl_put(j, "    fail %.*s._dc_member(cols, r, k, s, [", ql, Q);
    for (size_t i = 0; i < ed->items.count; i++) {
        dtpl_put(j, "%s", i == 0 ? "" : ", ");
        dtpl_member_text(j, ed->items.items[i]);
    }
    dtpl_put(j, "%s)\n\n\n", ed->items.count == 0 ? "\"\"][0:0]" : "]");

    dtpl_put(j, "task " DTPL_PH "%d(v: %.*s) -> str:\n", ph_text, el, ed->text);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[csv]: a member of %.*s as a "
             "cell.\"\"\"\n",
             el, ed->text);
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "    if v == %.*s.%.*s:\n", el, ed->text, (int)m->text_len,
                 m->text);
        dtpl_put(j, "        return ");
        dtpl_member_text(j, m);
        dtpl_put(j, "\n");
    }
    dtpl_put(j, "    fault(\"csv: not a member of %.*s\")\n", el, ed->text);
    dtpl_put(j, "    return \"\"\n\n\n");
}

/* Whether this check already injected the type's tasks: @p lex is one of
 * them. */
static bool
cd_done(tc_t *tc, const char *lex)
{
    return lex != NULL &&
           sig_lookup_any(tc, lex, (uint32_t)strlen(lex)) != NULL;
}

velo_error_code_t
synthesize_csv_struct(tc_t *tc, velo_ast_node_t *sdecl)
{
    if (cd_done(tc, cd_from_lex(tc, sdecl))) {
        return VELO_SUCCESS; /* a previous check's own injection */
    }
    if (method_lookup(sdecl, "from_csv", 8) != NULL ||
        method_lookup(sdecl, "to_csv", 6) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[csv]' on '%.*s': it already declares %s — remove one",
                (int)sdecl->text_len, sdecl->text,
                method_lookup(sdecl, "from_csv", 8) != NULL ? "from_csv"
                                                            : "to_csv");
        return VELO_ERROR_LANG_TYPE;
    }
    if (velo_ast_decl_is_generic(sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[csv]' on generic struct '%.*s' is not supported",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, sdecl, "csv", "cq")) {
        return VELO_ERROR_LANG_TYPE;
    }
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        type_t ft = tc_field_type(tc, f);
        bool optional = false;
        if (cd_cell(&ft, f->a, &optional) == NULL) {
            const type_t *why =
                ft.kind == TY_OPTIONAL && ft.elem != NULL ? ft.elem : &ft;
            const bool hint = why->kind == TY_ENUM && !cd_derives(why->sdecl);
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, f,
                "'@derive[csv]' on '%.*s': field '%.*s' of type %s is not a "
                "CSV cell (%s)",
                (int)sdecl->text_len, sdecl->text, (int)f->text_len, f->text,
                tn(*why),
                hint ? "add @derive[csv] to that type"
                     : "a cell is an int, float, bool, str, char or "
                       "@derive[csv] enum, or one of them | None");
            return VELO_ERROR_LANG_TYPE;
        }
    }
    const int ph_from = dtpl_ph(&j, cd_from_lex(tc, sdecl));
    const int ph_header = dtpl_ph(&j, cd_header_lex(tc, sdecl));
    const int ph_bind = dtpl_ph(&j, cd_bind_lex(tc, sdecl));
    const int ph_bindsock = dtpl_ph(&j, cd_bindsock_lex(tc, sdecl));
    const int ph_fromsock = dtpl_ph(&j, cd_fromsock_lex(tc, sdecl));
    const int ph_rows = dtpl_ph(&j, cd_rows_lex(tc, sdecl));
    const int ph_decode = dtpl_ph(&j, cd_decode_lex(tc, sdecl));
    const int ph_enc = dtpl_ph(&j, cd_enc_lex(tc, sdecl));
    const int ph_cells = dtpl_ph(&j, cd_cells_lex(tc, sdecl));
    bool minted = ph_from >= 0 && ph_header >= 0 && ph_bind >= 0 &&
                  ph_bindsock >= 0 && ph_fromsock >= 0 && ph_rows >= 0 &&
                  ph_decode >= 0 && ph_enc >= 0 && ph_cells >= 0;
    int *ph_def = calloc(sdecl->items.count + 1, sizeof *ph_def);
    if (ph_def == NULL) {
        j.oom = true;
    }
    for (size_t i = 0; ph_def != NULL && i < sdecl->items.count; i++) {
        ph_def[i] = -1;
        if (sdecl->items.items[i]->b != NULL) {
            ph_def[i] = dtpl_ph(&j, cd_def_lex(tc, sdecl, i));
            minted = minted && ph_def[i] >= 0;
        }
    }
    dtpl_put(&j, "\"\"\"Derived by @derive[csv].\"\"\"\n\n\n");
    if (ph_def != NULL) {
        cd_write_from_task(&j, ph_from, ph_def, sdecl->items.count);
        cd_write_def_tasks(&j, ph_def, sdecl->items.count);
    }
    cd_write_doors(&j, ph_from, ph_fromsock, ph_header, ph_bind, ph_bindsock,
                   ph_rows, ph_decode);
    cd_write_cells_task(&j, ph_cells);
    cd_write_enc_task(&j, ph_enc, ph_header, ph_cells);
    cd_write_to_csv(&j, ph_cells);
    free(ph_def);
    return dtpl_finish(&j, minted);
}

velo_error_code_t
synthesize_csv_enum(tc_t *tc, velo_ast_node_t *edecl, uint32_t mask)
{
    if (cd_done(tc, cd_cell_lex(tc, edecl))) {
        return VELO_SUCCESS; /* a previous check's own injection */
    }
    if ((mask & VELO_LANG_META_ENUM_FLAGS) != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, edecl,
                "'@derive[csv]' on '@flags' enum '%.*s' is not supported: a "
                "combination of flags has no member name to read",
                (int)edecl->text_len, edecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, edecl, "csv", "cq")) {
        return VELO_ERROR_LANG_TYPE;
    }
    j.str_enum = (mask & VELO_LANG_META_DERIVE_STR) != 0;
    const int ph_cell = dtpl_ph(&j, cd_cell_lex(tc, edecl));
    const int ph_text = dtpl_ph(&j, cd_text_lex(tc, edecl));
    dtpl_put(&j, "\"\"\"Derived by @derive[csv].\"\"\"\n\n\n");
    cd_write_enum_tasks(&j, ph_cell, ph_text);
    return dtpl_finish(&j, ph_cell >= 0 && ph_text >= 0);
}

/* ---- the call sites ------------------------------------------------------ */

const velo_ast_node_t *
csv_from_target(tc_t *tc, const velo_ast_node_t *callee)
{
    if (callee->kind != VELO_AST_ATTR || callee->text_len != 8 ||
        memcmp(callee->text, "from_csv", 8) != 0) {
        return NULL;
    }
    const velo_ast_node_t *sd = dtpl_named_type(tc, callee->a);
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
        method_lookup(sd, "from_csv", 8) != NULL) {
        return NULL;
    }
    return sd;
}

/* Whether @p arg is csv's own SocketReader (the struct the importing
 * module's `csv` names), so a reader of that type takes the parking door. */
static bool
cd_is_socket_reader(tc_t *tc, const velo_ast_node_t *arg)
{
    type_t at = check_expr(tc, arg);
    if (tc->failed || at.kind != TY_STRUCT || at.sdecl == NULL) {
        return false;
    }
    const char *q = NULL;
    uint32_t ql = 0;
    if (!dtpl_module_qualifier(tc, tc->cur_mod, "csv", &q, &ql)) {
        return false;
    }
    int mod = module_lookup(tc, q, ql);
    return mod >= 0 &&
           module_member_struct(tc, mod, "SocketReader", 12) == at.sdecl;
}

/* The argument named @p kw, or the positional one at @p pos (NULL when
 * neither is written). */
static const velo_ast_node_t *
cd_arg(const velo_ast_node_t *node, size_t pos, const char *kw)
{
    const size_t kl = strlen(kw);
    const velo_ast_node_t *found = NULL;
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        if (a->kind == VELO_AST_KWARG) {
            if (a->text_len == kl && memcmp(a->text, kw, kl) == 0) {
                found = a->a;
            }
        } else if (i == pos) {
            found = a;
        }
    }
    return found;
}

type_t
check_csv_from_call(tc_t *tc, const velo_ast_node_t *node,
                    velo_ast_node_t *callee, const velo_ast_node_t *sd)
{
    /* A SocketReader as the reader (third or `reader=`) takes its own
     * door. Checked again after the rewrite: idempotent. */
    const velo_ast_node_t *rd = cd_arg(node, 2, "reader");
    bool sock = false;
    if (rd != NULL) {
        sock = cd_is_socket_reader(tc, rd);
        if (tc->failed) {
            return scalar(TY_ANY);
        }
    }
    return dtpl_call_minted(tc, node, callee, sd,
                            sock ? cd_fromsock_lex(tc, sd)
                                 : cd_from_lex(tc, sd),
                            "'from_csv'", "csv", VELO_LANG_META_DERIVE_CSV);
}

const velo_ast_node_t *
csv_door_target(tc_t *tc, const velo_ast_node_t *callee, int *door)
{
    static const struct {
        const char *name;
        int door;
    } doors[] = {{"bind", CSV_DOOR_BIND},
                 {"decode", CSV_DOOR_DECODE},
                 {"decode_rows", CSV_DOOR_ROWS},
                 {"header", CSV_DOOR_HEADER}};
    for (size_t i = 0; i < sizeof doors / sizeof *doors; i++) {
        const velo_ast_node_t *ty = dtpl_index_door(
            tc, callee, "csv", doors[i].name, (uint32_t)strlen(doors[i].name));
        if (ty != NULL) {
            *door = doors[i].door;
            return ty;
        }
    }
    return NULL;
}

type_t
check_csv_door_call(tc_t *tc, const velo_ast_node_t *node,
                    velo_ast_node_t *callee, const velo_ast_node_t *tyexpr,
                    int door)
{
    const char *what = door == CSV_DOOR_BIND     ? "'csv.bind[T]'"
                       : door == CSV_DOOR_ROWS   ? "'csv.decode_rows[T]'"
                       : door == CSV_DOOR_HEADER ? "'csv.header[T]'"
                                                 : "'csv.decode[T]'";
    const velo_ast_node_t *sd = dtpl_named_type(tc, tyexpr);
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, tyexpr,
                "%s needs a @derive[csv] struct for T (a row is a struct)",
                what);
        return scalar(TY_ANY);
    }
    /* `csv.bind[T](r)` over a SocketReader takes its own door (its header
     * read parks), written first or as `r=`. Checked again after the
     * rewrite: idempotent. */
    bool sock = false;
    const velo_ast_node_t *rd =
        door == CSV_DOOR_BIND ? cd_arg(node, 0, "r") : NULL;
    if (rd != NULL) {
        sock = cd_is_socket_reader(tc, rd);
        if (tc->failed) {
            return scalar(TY_ANY);
        }
    }
    const char *lex = sock                      ? cd_bindsock_lex(tc, sd)
                      : door == CSV_DOOR_BIND   ? cd_bind_lex(tc, sd)
                      : door == CSV_DOOR_ROWS   ? cd_rows_lex(tc, sd)
                      : door == CSV_DOOR_HEADER ? cd_header_lex(tc, sd)
                                                : cd_decode_lex(tc, sd);
    return dtpl_call_minted(tc, node, callee, sd, lex, what, "csv",
                            VELO_LANG_META_DERIVE_CSV);
}

bool
csv_encode_target(tc_t *tc, const velo_ast_node_t *callee)
{
    if (callee->kind == VELO_AST_INDEX) {
        return callee->b != NULL && callee->items.count == 0 &&
               dtpl_is_module_member(tc, callee->a, "csv", "encode", 6);
    }
    return dtpl_is_module_member(tc, callee, "csv", "encode", 6);
}

/* `csv.encode(xs)` / `csv.encode[T](xs)`: xs must be a List of a
 * `@derive[csv]` struct (T, when named), checked here so the error names the
 * call; the callee is then rewritten into that struct's minted encoder. */
type_t
check_csv_encode_call(tc_t *tc, const velo_ast_node_t *node,
                      velo_ast_node_t *callee)
{
    const velo_ast_node_t *named = NULL;
    if (callee->kind == VELO_AST_INDEX) {
        named = dtpl_named_type(tc, callee->b);
        if (named == NULL || named->kind != VELO_AST_STRUCT_DECL ||
            !cd_derives(named)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee->b,
                    "'csv.encode[T]' needs a @derive[csv] struct for T");
            return scalar(TY_ANY);
        }
    }
    if (node->items.count < 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'csv.encode' takes the list of rows to write");
        return scalar(TY_ANY);
    }
    /* Checked again by check_task_sig_call after the rewrite: checking an
     * expression twice must stay idempotent. */
    const velo_ast_node_t *arg = node->items.items[0];
    type_t at = check_expr(tc, arg);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *target = named;
    if (at.kind == TY_LIST && at.elem != NULL && at.elem->kind == TY_STRUCT &&
        (named == NULL || at.elem->sdecl == named)) {
        target = at.elem->sdecl;
    } else if (!(named != NULL && at.kind == TY_LIST && at.elem == NULL)) {
        target = NULL; /* only an empty literal takes T's element */
    }
    if (target == NULL || !cd_derives(target)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "'csv.encode' needs a List of a @derive[csv] struct%s%.*s, got "
                "%s",
                named != NULL ? " " : "",
                named != NULL ? (int)named->text_len : 0,
                named != NULL ? named->text : "", tn(at));
        return scalar(TY_ANY);
    }
    return dtpl_call_minted(tc, node, callee, target, cd_enc_lex(tc, target),
                            "'csv.encode'", "csv", VELO_LANG_META_DERIVE_CSV);
}
