/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_toml.c
 * @brief Checker: `@derive[toml]` on a struct, an enum or a sum type, and its
 *        call sites `T.from_toml(v, strict=True)`,
 *        `toml.decode[T](text, strict=True, file="")`,
 *        `toml.load[T](path, strict=True, max_bytes=toml.max_file_bytes)`
 *        and `toml.update[T](doc, x)` (docs/settings-design.md sections 3
 *        and 5).
 *
 * A derived type gets four hidden tasks, plus one per defaulted field of a
 * struct:
 *
 *     task <T>___I___tomlin<mod>(v: toml.Toml, strict: bool, path: str,
 *                                tag: str, file: str) -> T ! toml.TomlError
 *                                      the decoder, at a key path; a sum's
 *                                      variant is decoded with its tag key
 *                                      ("type") known
 *     task <T>___I___fromtoml<mod>(v, strict=True)      `T.from_toml`
 *     task <T>___I___tomldecode<mod>(text, strict=True, file="")
 *                                                        `toml.decode[T]`
 *     task <T>___I___tomlload<mod>(path, strict=True, max_bytes=...)
 *                                                        `toml.load[T]`
 *     task <T>___I___tomldef<k><mod>() -> <field type>  field k's default,
 *                                      a clone of the declared expression,
 *                                      evaluated only for an absent key
 *     task <T>___I___tomlupdate<mod>(mut doc, x)          `toml.update[T]`
 *                                      (a struct or a sum): decodes the
 *                                      document as T, not strict, and writes
 *                                      the keys whose value in x differs
 *
 * The settings rules json lacks: an absent key takes the field's default; a
 * field annotated `| None` with no default is None; an absent struct-typed
 * field with neither decodes an empty table (its own defaults apply), unless
 * the struct reaches itself that way (refused here); any other absent field
 * is a "missing key" error at its table. With `strict` (the default) a key no
 * field names is an error, checked after the fields decode.
 *
 * The bodies are written as velo source through the shared template
 * (typecheck_derive_tpl.h) and call toml's private `_td_*` tasks: that is
 * their contract with toml.velo. The type's module must import toml.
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

/* Whether struct, enum or sum @p d carries `@derive[toml]`. */
static bool
td_derives(const velo_ast_node_t *d)
{
    return dtpl_derives(d, VELO_LANG_META_DERIVE_TOML);
}

/* The minted names, one spelling per role: the mint and every caller read
 * these. */
static const char *
td_in_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "tomlin");
}

static const char *
td_from_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "fromtoml");
}

static const char *
td_decode_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "tomldecode");
}

static const char *
td_load_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "tomlload");
}

static const char *
td_out_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "tomlout");
}

static const char *
td_enc_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "tomlenc");
}

static const char *
td_upd_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "tomlupdate");
}

static const char *
td_sload_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "settingsload");
}

static const char *
td_sexplain_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "settingsexplain");
}

static const char *
td_def_lex(tc_t *tc, const velo_ast_node_t *sd, size_t field)
{
    char role[32];
    (void)snprintf(role, sizeof role, "tomldef%zu", field);
    return derived_task_lex(tc, sd, role);
}

/* Which of datetime's types struct @p sd is: "datetime", "date", "time", or
 * NULL for any other struct. */
static const char *
td_datetime_kind(const tc_t *tc, const velo_ast_node_t *sd)
{
    const char *path = module_path(tc, sd->mod_id);
    if (path == NULL || strcmp(path, "<datetime>") != 0) {
        return NULL;
    }
    if (sd->text_len == 8 && memcmp(sd->text, "DateTime", 8) == 0) {
        return "datetime";
    }
    if (sd->text_len == 4 && memcmp(sd->text, "Date", 4) == 0) {
        return "date";
    }
    if (sd->text_len == 4 && memcmp(sd->text, "Time", 4) == 0) {
        return "time";
    }
    return NULL;
}

/* Whether field type @p t (annotated @p ann) has a TOML form; on false,
 * @p why names the part that has none. */
static bool
td_type_ok(const tc_t *tc, const type_t *t, const velo_ast_node_t *ann,
           const type_t **why)
{
    *why = t;
    if (t->kind == TY_OPTIONAL && t->elem != NULL && ann != NULL &&
        ann->kind == VELO_AST_OPTIONAL_TYPE) {
        return td_type_ok(tc, t->elem, ann->a, why); /* absent <-> None */
    }
    if (ann != NULL && ann->kind == VELO_AST_OPTIONAL_TYPE) {
        /* `Pt | None` IS `Pt`: a struct is already nullable */
        return td_type_ok(tc, t, ann->a, why);
    }
    if (t->refine != NULL || ann == NULL || ann->kind != VELO_AST_TYPE) {
        return false;
    }
    switch (t->kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING:
        return true;
    case TY_STRUCT:
        return td_datetime_kind(tc, t->sdecl) != NULL ||
               (td_derives(t->sdecl) && !velo_ast_decl_is_generic(t->sdecl));
    case TY_ENUM:
    case TY_SUM:
        return td_derives(t->sdecl);
    case TY_LIST:
        return t->elem != NULL && ann->items.count == 1 &&
               td_type_ok(tc, t->elem, ann->items.items[0], why);
    case TY_DICT:
        return t->elem != NULL && t->key != NULL && t->key->kind == TY_STRING &&
               t->key->refine == NULL && ann->items.count == 2 &&
               td_type_ok(tc, t->elem, ann->items.items[1], why);
    default:
        return false;
    }
}

/* The struct an absent field @p f of type @p ft decodes from an empty table,
 * or NULL: a struct-typed field (not a datetime) with no default and not
 * annotated `| None`. */
static const velo_ast_node_t *
td_empty_table_struct(const tc_t *tc, const velo_ast_node_t *f,
                      const type_t *ft)
{
    if (f->b != NULL || ft->kind != TY_STRUCT ||
        (f->a != NULL && f->a->kind == VELO_AST_OPTIONAL_TYPE) ||
        td_datetime_kind(tc, ft->sdecl) != NULL) {
        return NULL;
    }
    return ft->sdecl;
}

/* The structs a self-reach walk has met: visited, and the work to do. */
typedef struct {
    const velo_ast_node_t **items;
    size_t count;
    size_t cap;
} td_seen_t;

/* Add @p sd to @p seen unless it is there; false when out of memory. */
static bool
td_seen_add(td_seen_t *seen, const velo_ast_node_t *sd)
{
    for (size_t k = 0; k < seen->count; k++) {
        if (seen->items[k] == sd) {
            return true;
        }
    }
    if (seen->count == seen->cap) {
        size_t cap = seen->cap == 0 ? 16 : seen->cap * 2;
        const velo_ast_node_t **g = (const velo_ast_node_t **)realloc(
            (void *)seen->items, cap * sizeof *g);
        if (g == NULL) {
            return false;
        }
        seen->items = g;
        seen->cap = cap;
    }
    seen->items[seen->count++] = sd;
    return true;
}

/* Whether decoding an absent table of struct @p start reaches struct
 * @p target again, through struct-typed fields that decode an empty table:
 * 1 yes, 0 no, -1 out of memory. Each struct is visited once, so a wide or
 * cyclic graph of structs costs time linear in its fields. */
static int
td_reaches(tc_t *tc, const velo_ast_node_t *target,
           const velo_ast_node_t *start)
{
    td_seen_t seen = {0};
    int found = td_seen_add(&seen, start) ? 0 : -1;
    for (size_t next = 0; found == 0 && next < seen.count; next++) {
        const velo_ast_node_t *cur = seen.items[next];
        for (size_t i = 0; i < cur->items.count && found == 0; i++) {
            const velo_ast_node_t *f = cur->items.items[i];
            type_t ft = tc_field_type(tc, f);
            const velo_ast_node_t *sd = td_empty_table_struct(tc, f, &ft);
            if (sd == target) {
                found = 1;
            } else if (sd != NULL && !td_seen_add(&seen, sd)) {
                found = -1;
            }
        }
    }
    free((void *)seen.items);
    return found;
}

/* ---- the decoder --------------------------------------------------------
 *
 * td_decode writes the statements that bind local `tq<n>` (returned) to the
 * value of Toml expression @p w (a local's name) at key-path expression
 * @p path, for type @p t. A value present in the file is never None. */
static int
td_decode(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann, const char *w,
          const char *path, int depth)
{
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    if (ann == NULL &&
        (t->kind == TY_OPTIONAL || t->kind == TY_LIST || t->kind == TY_DICT)) {
        j->oom = true; /* unreachable: td_type_ok needs the annotation */
        return -1;
    }
    if (t->kind == TY_OPTIONAL) {
        return td_decode(j, t->elem, ann->a, w, path, depth);
    }
    if (ann != NULL && ann->kind == VELO_AST_OPTIONAL_TYPE) {
        return td_decode(j, t, ann->a, w, path, depth);
    }
    int d = j->tmp++;
    switch (t->kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING: {
        const char *fn = t->kind == TY_INT     ? "int"
                         : t->kind == TY_FLOAT ? "float"
                         : t->kind == TY_BOOL  ? "bool"
                                               : "str";
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %.*s._td_%s(%s, %s, file) !\n", d, ql, Q, fn, w,
                 path);
        return d;
    }
    case TY_STRUCT: {
        const char *dt = td_datetime_kind(j->tc, t->sdecl);
        dtpl_indent(j, depth);
        if (dt != NULL) {
            dtpl_put(j, "tq%d = %.*s._td_%s(%s, %s, file) !\n", d, ql, Q, dt, w,
                     path);
            return d;
        }
        int ph = dtpl_ph(j, td_in_lex(j->tc, t->sdecl));
        dtpl_put(j, "tq%d = " DTPL_PH "%d(%s, strict, %s, \"\", file) !\n", d,
                 ph, w, path);
        return d;
    }
    case TY_ENUM:
    case TY_SUM: {
        int ph = dtpl_ph(j, td_in_lex(j->tc, t->sdecl));
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = " DTPL_PH "%d(%s, strict, %s, \"\", file) !\n", d,
                 ph, w, path);
        return d;
    }
    case TY_LIST: {
        int a = j->tmp++;
        int i = j->tmp++;
        int e = j->tmp++;
        char ew[32];
        char ep[32];
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %.*s._td_arr(%s, %s, file) !\n", a, ql, Q, w, path);
        dtpl_indent(j, depth);
        dtpl_put(j, "mut tq%d: ", d);
        dtpl_type(j, ann);
        dtpl_put(j, " = []\n");
        dtpl_indent(j, depth);
        dtpl_put(j, "mut tq%d: int = 0\n", i);
        dtpl_indent(j, depth);
        dtpl_put(j, "for tq%d in tq%d:\n", e, a);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%dp = %s + \"[\" + str(tq%d) + \"]\"\n", e, path, i);
        (void)snprintf(ew, sizeof ew, "tq%d", e);
        (void)snprintf(ep, sizeof ep, "tq%dp", e);
        int x = td_decode(j, t->elem, ann->items.items[0], ew, ep, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%d.append(tq%d)\n", d, x);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%d += 1\n", i);
        return d;
    }
    case TY_DICT: {
        int o = j->tmp++;
        int e = j->tmp++;
        char ew[32];
        char ep[32];
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %.*s._td_tab(%s, %s, file) !\n", o, ql, Q, w, path);
        dtpl_indent(j, depth);
        dtpl_put(j, "mut tq%d: ", d);
        dtpl_type(j, ann);
        dtpl_put(j, " = {}\n");
        dtpl_indent(j, depth);
        dtpl_put(j, "for tq%d in tq%d.entries:\n", e, o);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%dv = tq%d.value\n", e, e);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%dp = %.*s._td_key(%s, tq%d.key)\n", e, ql, Q, path, e);
        (void)snprintf(ew, sizeof ew, "tq%dv", e);
        (void)snprintf(ep, sizeof ep, "tq%dp", e);
        int x = td_decode(j, t->elem, ann->items.items[1], ew, ep, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%d[tq%d.key] = tq%d\n", d, e, x);
        return d;
    }
    default:
        j->oom = true; /* unreachable: td_type_ok vetted every field */
        return d;
    }
}

/* The head of decoder task @p ph_in for the type being derived. */
static void
td_write_in_head(dtpl_t *j, int ph_in)
{
    const velo_ast_node_t *d = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j,
             "task " DTPL_PH
             "%d(v: %.*s.Toml, strict: bool, path: str, tag: str, file: str) "
             "-> %.*s ! %.*s.TomlError:\n",
             ph_in, ql, Q, (int)d->text_len, d->text, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[toml]: decode at a key "
                "path.\"\"\"\n");
}

/* Where field @p f is declared, for a "missing key" error: `<file>:<line>`
 * for an imported module, `line <n>` for the program's own file. */
static void
td_put_declared_at(dtpl_t *j, const velo_ast_node_t *f)
{
    const char *path = module_path(j->tc, j->decl->mod_id);
    if (path != NULL) {
        const char *base = strrchr(path, '/');
        base = base != NULL ? base + 1 : path;
        dtpl_put(j, "declared at %s:%u", base, (unsigned)f->line);
    } else {
        dtpl_put(j, "declared at line %u", (unsigned)f->line);
    }
}

/* The decoder task of a struct: the table, each field (its value, or what an
 * absent key means for it), the strict rule, then construct. */
static void
td_write_in_task(dtpl_t *j, int ph_in, const int *ph_def, size_t n_def)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    td_write_in_head(j, ph_in);
    dtpl_put(j, "    tqt = %.*s._td_tab(v, path, file) !\n", ql, Q);
    for (size_t i = 0; i < sd->items.count && i < n_def && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        const int fl = (int)f->text_len;
        type_t ft = tc_field_type(j->tc, f);
        int w = j->tmp++;
        char wn[32];
        char pn[32];
        (void)snprintf(wn, sizeof wn, "tq%d", w);
        (void)snprintf(pn, sizeof pn, "tq%dp", w);
        dtpl_put(j, "    mut tqf%zu: ", i);
        dtpl_type(j, f->a);
        dtpl_put(j, "\n");
        dtpl_put(j, "    if %.*s._td_has(tqt, \"%.*s\"):\n", ql, Q, fl,
                 f->text);
        dtpl_put(j, "        tq%d = %.*s._td_at(tqt, \"%.*s\")\n", w, ql, Q, fl,
                 f->text);
        dtpl_put(j, "        tq%dp = %.*s._td_key(path, \"%.*s\")\n", w, ql, Q,
                 fl, f->text);
        int x = td_decode(j, &ft, f->a, wn, pn, 2);
        dtpl_put(j, "        tqf%zu = tq%d\n", i, x);
        dtpl_put(j, "    else:\n");
        const velo_ast_node_t *empty = td_empty_table_struct(j->tc, f, &ft);
        if (f->b != NULL) {
            dtpl_put(j, "        tqf%zu = " DTPL_PH "%d()\n", i, ph_def[i]);
        } else if (f->a != NULL && f->a->kind == VELO_AST_OPTIONAL_TYPE) {
            dtpl_put(j, "        tqf%zu = None\n", i);
        } else if (empty != NULL) {
            int ph = dtpl_ph(j, td_in_lex(j->tc, empty));
            dtpl_put(j,
                     "        tqf%zu = " DTPL_PH
                     "%d(%.*s._td_empty(tqt), strict, %.*s._td_key(path, "
                     "\"%.*s\"), \"\", file) !\n",
                     i, ph, ql, Q, ql, Q, fl, f->text);
        } else {
            dtpl_put(j,
                     "        fail %.*s._td_missing(tqt, path, \"%.*s\", "
                     "file, \"",
                     ql, Q, fl, f->text);
            td_put_declared_at(j, f);
            dtpl_put(j, "\")\n");
        }
    }
    dtpl_put(j, "    if strict:\n");
    dtpl_put(j, "        %.*s._td_known(tqt, [", ql, Q);
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        dtpl_put(j, "%s\"%.*s\"", i == 0 ? "" : ", ", (int)f->text_len,
                 f->text);
    }
    dtpl_put(j, "%s, tag, path, file) !\n",
             sd->items.count == 0 ? "\"\"][0:0]" : "]");
    dtpl_put(j, "    return %.*s(", (int)sd->text_len, sd->text);
    for (size_t i = 0; i < sd->items.count; i++) {
        dtpl_put(j, "%stqf%zu", i == 0 ? "" : ", ", i);
    }
    dtpl_put(j, ")\n\n\n");
}

/* One task per defaulted field of the struct: its declared default, built
 * only when the key is absent. */
static void
td_write_def_tasks(dtpl_t *j, const int *ph_def, size_t n_def)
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
                 ":\n    \"\"\"Derived by @derive[toml]: the default of "
                 "'%.*s'.\"\"\"\n    return " DTPL_EX "%d\n\n\n",
                 (int)f->text_len, f->text, ex);
    }
}

/* ---- the encoder ---------------------------------------------------------
 *
 * `x.to_toml()` builds the value's Toml tree with no positions (line and col
 * 0); `toml.encode(x)` writes that tree through toml's `_te_doc`, the one
 * writer of the layout. td_encode writes the statements that bind local
 * `tq<n>` (returned) to the Toml form of expression @p s of type @p t, which
 * is not None. */
static void td_slot(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann,
                    const char *s, int depth, bool none_faults, const char *pre,
                    const char *post);

static int
td_encode(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann, const char *s,
          int depth)
{
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    int d = j->tmp++;
    if (ann == NULL && (t->kind == TY_LIST || t->kind == TY_DICT)) {
        j->oom = true; /* unreachable: td_type_ok needs the annotation */
        return d;
    }
    switch (t->kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING: {
        const char *v = t->kind == TY_INT     ? "TInt"
                        : t->kind == TY_FLOAT ? "TFloat"
                        : t->kind == TY_BOOL  ? "TBool"
                                              : "TStr";
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %.*s.%s(%s, 0, 0)\n", d, ql, Q, v, s);
        return d;
    }
    case TY_STRUCT: {
        const char *dt = td_datetime_kind(j->tc, t->sdecl);
        dtpl_indent(j, depth);
        if (dt != NULL) {
            const char *v = strcmp(dt, "datetime") == 0 ? "TDateTime"
                            : strcmp(dt, "date") == 0   ? "TDate"
                                                        : "TTime";
            dtpl_put(j, "tq%d = %.*s.%s(%s, 0, 0)\n", d, ql, Q, v, s);
            return d;
        }
        dtpl_put(j, "tq%d = %s.to_toml()\n", d, s);
        return d;
    }
    case TY_ENUM:
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %s.to_toml()\n", d, s);
        return d;
    case TY_SUM: {
        int ph = dtpl_ph(j, td_out_lex(j->tc, t->sdecl));
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = " DTPL_PH "%d(%s)\n", d, ph, s);
        return d;
    }
    case TY_LIST: {
        int l = j->tmp++;
        int e = j->tmp++;
        char en[32];
        char pre[48];
        dtpl_indent(j, depth);
        dtpl_put(j, "mut tq%d: List[%.*s.Toml] = []\n", l, ql, Q);
        dtpl_indent(j, depth);
        dtpl_put(j, "for tq%d in %s:\n", e, s);
        (void)snprintf(en, sizeof en, "tq%d", e);
        (void)snprintf(pre, sizeof pre, "tq%d.append(", l);
        td_slot(j, t->elem, ann->items.items[0], en, depth + 1, true, pre, ")");
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %.*s.TArr(tq%d, 0, 0)\n", d, ql, Q, l);
        return d;
    }
    case TY_DICT: {
        int l = j->tmp++;
        int k = j->tmp++;
        char vn[32];
        char pre[96];
        dtpl_indent(j, depth);
        dtpl_put(j, "mut tq%d: List[%.*s.TEntry] = []\n", l, ql, Q);
        dtpl_indent(j, depth);
        dtpl_put(j, "for tq%d in %s:\n", k, s);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "tq%dv = %s[tq%d]\n", k, s, k);
        (void)snprintf(vn, sizeof vn, "tq%dv", k);
        (void)snprintf(pre, sizeof pre, "tq%d.append(%.*s.TEntry(tq%d, ", l, ql,
                       Q, k);
        td_slot(j, t->elem, ann->items.items[1], vn, depth + 1, false, pre,
                ", 0, 0, 0))");
        dtpl_indent(j, depth);
        dtpl_put(j, "tq%d = %.*s._te_table(tq%d)\n", d, ql, Q, l);
        return d;
    }
    default:
        j->oom = true; /* unreachable: td_type_ok vetted every field */
        return d;
    }
}

/* The statements that put the Toml form of @p s (type @p t, annotated
 * @p ann) through `<pre>tq<n><post>`. A None is left out (a field or a Dict
 * value: TOML has no null, and absent reads back as None) or, with
 * @p none_faults (an array element, whose index would shift), faults. */
static void
td_slot(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann, const char *s,
        int depth, bool none_faults, const char *pre, const char *post)
{
    bool nullable = false;
    if (t->kind == TY_OPTIONAL) {
        if (ann == NULL || t->elem == NULL) {
            j->oom = true; /* unreachable: td_type_ok needs the annotation */
            return;
        }
        t = t->elem;
        ann = ann->a;
        nullable = true;
    }
    if (ann != NULL && ann->kind == VELO_AST_OPTIONAL_TYPE) {
        ann = ann->a;
    }
    nullable = nullable || t->kind == TY_STRUCT || t->kind == TY_SUM;
    if (!nullable) {
        int x = td_encode(j, t, ann, s, depth);
        dtpl_indent(j, depth);
        dtpl_put(j, "%stq%d%s\n", pre, x, post);
        return;
    }
    /* bound to a local: only a local's None test narrows */
    int v = j->tmp++;
    char vn[32];
    (void)snprintf(vn, sizeof vn, "tq%d", v);
    dtpl_indent(j, depth);
    dtpl_put(j, "tq%d = %s\n", v, s);
    dtpl_indent(j, depth);
    dtpl_put(j, "if tq%d is not None:\n", v);
    int x = td_encode(j, t, ann, vn, depth + 1);
    dtpl_indent(j, depth + 1);
    dtpl_put(j, "%stq%d%s\n", pre, x, post);
    if (none_faults) {
        dtpl_indent(j, depth);
        dtpl_put(j, "else:\n");
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "fault(\"toml: None in an array has no TOML form\")\n");
    }
}

/* The entry statements of struct @p sd's fields into `tqout`, read from
 * `<recv>.<field>` or, when @p recv is NULL, from the locals tq<base + i>. */
static void
td_write_out_fields(dtpl_t *j, const velo_ast_node_t *sd, const char *recv,
                    int base, int depth)
{
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    for (size_t i = 0; i < sd->items.count && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        type_t ft = tc_field_type(j->tc, f);
        char local[32];
        char pre[128];
        (void)snprintf(local, sizeof local, "tq%d", base + (int)i);
        (void)snprintf(pre, sizeof pre, "tqout.append(%.*s.TEntry(\"%.*s\", ",
                       ql, Q, (int)f->text_len, f->text);
        char *sn = recv != NULL ? dtpl_field_expr(j, recv, f) : local;
        if (sn == NULL) {
            return;
        }
        td_slot(j, &ft, f->a, sn, depth, false, pre, ", 0, 0, 0))");
        if (sn != local) {
            free(sn);
        }
    }
}

/* `to_toml` of a struct, inside a `struct <T>:` wrapper the graft unwraps:
 * its table, a None field left out. */
static void
td_write_to_toml(dtpl_t *j)
{
    const velo_ast_node_t *sd = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j, "struct %.*s:\n", (int)sd->text_len, sd->text);
    dtpl_put(j, "    def to_toml(self) -> %.*s.Toml:\n", ql, Q);
    dtpl_put(j, "        \"\"\"Derived by @derive[toml]: this value as a Toml "
                "tree, with no positions.\"\"\"\n");
    dtpl_put(j, "        mut tqout: List[%.*s.TEntry] = []\n", ql, Q);
    td_write_out_fields(j, sd, "self", 0, 2);
    dtpl_put(j, "        return %.*s._te_table(tqout)\n", ql, Q);
}

/* `to_toml` of an enum, inside a `struct <E>:` wrapper the graft unwraps:
 * the member's string (dtpl_member_text), as the decoder reads it. */
static void
td_write_enum_to_toml(dtpl_t *j)
{
    const velo_ast_node_t *ed = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int el = (int)ed->text_len;
    dtpl_put(j, "struct %.*s:\n", el, ed->text);
    dtpl_put(j, "    def to_toml(self) -> %.*s.Toml:\n", ql, Q);
    dtpl_put(j, "        \"\"\"Derived by @derive[toml]: this member as a Toml "
                "string.\"\"\"\n");
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "        if self == %.*s.%.*s:\n", el, ed->text,
                 (int)m->text_len, m->text);
        dtpl_put(j, "            return %.*s.TStr(", ql, Q);
        dtpl_member_text(j, m);
        dtpl_put(j, ", 0, 0)\n");
    }
    dtpl_put(j, "        fault(\"toml: not a member of %.*s\")\n", el,
             ed->text);
    dtpl_put(j, "        return %.*s.TStr(\"\", 0, 0)\n", ql, Q);
}

/* The tree builder of a sum: each variant destructured, its table written
 * with the tag key "type" first. */
static void
td_write_sum_out_task(dtpl_t *j, int ph_out)
{
    const velo_ast_node_t *sum = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j, "task " DTPL_PH "%d(v: %.*s) -> %.*s.Toml:\n", ph_out,
             (int)sum->text_len, sum->text, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[toml]: this value as a Toml "
                "tree, with no positions.\"\"\"\n");
    dtpl_put(j, "    match v:\n");
    for (size_t i = 0; i < sum->items.count && !j->oom; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(j->tc, sum, v);
        if (vd == NULL) {
            j->oom = true; /* unreachable: synthesize_toml_sum resolved it */
            return;
        }
        int base = j->tmp;
        j->tmp += (int)vd->items.count;
        dtpl_put_variant_case(j, v);
        for (size_t k = 0; k < vd->items.count; k++) {
            dtpl_put(j, "%stq%d", k == 0 ? "" : ", ", base + (int)k);
        }
        dtpl_put(j, "):\n");
        dtpl_put(j, "            mut tqout: List[%.*s.TEntry] = []\n", ql, Q);
        dtpl_put(j,
                 "            tqout.append(%.*s.TEntry(\"type\", "
                 "%.*s.TStr(\"%.*s\", 0, 0), 0, 0, 0))\n",
                 ql, Q, ql, Q, (int)v->text_len, v->text);
        td_write_out_fields(j, vd, NULL, base, 3);
        dtpl_put(j, "            return %.*s._te_table(tqout)\n", ql, Q);
    }
    dtpl_put(j, "        case _:\n");
    dtpl_put(j, "            fault(\"toml: None has no TOML form\")\n");
    dtpl_put(j, "    return %.*s.TStr(\"\", 0, 0)\n\n\n", ql, Q);
}

/* `toml.encode` of a struct or a sum: the document its tree writes. */
static void
td_write_enc_task(dtpl_t *j, int ph_enc, int ph_out)
{
    const velo_ast_node_t *d = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j, "task " DTPL_PH "%d(v: %.*s) -> str:\n", ph_enc,
             (int)d->text_len, d->text);
    dtpl_put(j, "    \"\"\"Derived by @derive[toml]: `toml.encode`.\"\"\"\n");
    dtpl_put(j, "    if v == None:\n");
    dtpl_put(j, "        fault(\"toml.encode(): None has no TOML form\")\n");
    if (ph_out >= 0) {
        dtpl_put(j, "    return %.*s._te_doc(" DTPL_PH "%d(v))\n\n\n", ql, Q,
                 ph_out);
    } else {
        dtpl_put(j, "    return %.*s._te_doc(v.to_toml())\n\n\n", ql, Q);
    }
}

/* `toml.update[T]` of a struct or a sum: the document decoded as T (not
 * strict: a key T does not name is the user's), then toml's `_tu_apply`
 * writes each key whose value in x's tree differs from the decoded one's,
 * so a default the document leaves out stays out. @p ph_out is the sum's
 * tree builder, -1 for a struct (its `to_toml`). */
static void
td_write_update_task(dtpl_t *j, int ph_upd, int ph_in, int ph_out)
{
    const velo_ast_node_t *d = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(mut doc: %.*s.TomlDoc, x: %.*s) -> None ! "
             "%.*s.TomlError:\n",
             ph_upd, ql, Q, (int)d->text_len, d->text, ql, Q);
    dtpl_put(j, "    \"\"\"Derived by @derive[toml]: `toml.update`.\"\"\"\n");
    dtpl_put(j, "    if x == None:\n");
    dtpl_put(j, "        fault(\"toml.update(): None has no TOML form\")\n");
    dtpl_put(j, "    tqv = %.*s._tu_tree(doc) !\n", ql, Q);
    dtpl_put(j, "    tqd = " DTPL_PH "%d(tqv, False, \"\", \"\", doc.file) !\n",
             ph_in);
    if (ph_out >= 0) {
        dtpl_put(j,
                 "    %.*s._tu_apply(doc, " DTPL_PH "%d(x), " DTPL_PH
                 "%d(tqd)) !\n",
                 ql, Q, ph_out, ph_out);
    } else {
        dtpl_put(j, "    %.*s._tu_apply(doc, x.to_toml(), tqd.to_toml()) !\n",
                 ql, Q);
    }
    dtpl_put(j, "    return None\n\n\n");
}

/* The decoder task of an enum: a string naming a member. */
static void
td_write_enum_in_task(dtpl_t *j, int ph_in)
{
    const velo_ast_node_t *ed = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int el = (int)ed->text_len;
    td_write_in_head(j, ph_in);
    dtpl_put(j, "    tqs = %.*s._td_str(v, path, file) !\n", ql, Q);
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "    if tqs == ");
        dtpl_member_text(j, m);
        dtpl_put(j, ":\n");
        dtpl_put(j, "        return %.*s.%.*s\n", el, ed->text,
                 (int)m->text_len, m->text);
    }
    dtpl_put(j, "    fail %.*s._td_member(v, [", ql, Q);
    for (size_t i = 0; i < ed->items.count; i++) {
        dtpl_put(j, "%s", i == 0 ? "" : ", ");
        dtpl_member_text(j, ed->items.items[i]);
    }
    dtpl_put(j, "%s, path, file)\n\n\n",
             ed->items.count == 0 ? "\"\"][0:0]" : "]");
}

/* The decoder task of a sum: the tag key "type" picks the variant, whose own
 * decoder reads the table with the tag known. No field can share the tag's
 * name: `type` is a keyword. */
static void
td_write_sum_in_task(dtpl_t *j, int ph_in)
{
    const velo_ast_node_t *sum = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    td_write_in_head(j, ph_in);
    dtpl_put(j, "    tqt = %.*s._td_tab(v, path, file) !\n", ql, Q);
    dtpl_put(j, "    if not %.*s._td_has(tqt, \"type\"):\n", ql, Q);
    dtpl_put(
        j,
        "        fail %.*s._td_missing(tqt, path, \"type\", file, \"the tag "
        "naming a %.*s variant\")\n",
        ql, Q, (int)sum->text_len, sum->text);
    dtpl_put(j, "    tqtv = %.*s._td_at(tqt, \"type\")\n", ql, Q);
    dtpl_put(j, "    tqtp = %.*s._td_key(path, \"type\")\n", ql, Q);
    dtpl_put(j, "    tqs = %.*s._td_str(tqtv, tqtp, file) !\n", ql, Q);
    for (size_t i = 0; i < sum->items.count && !j->oom; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(j->tc, sum, v);
        int ph = vd != NULL ? dtpl_ph(j, td_in_lex(j->tc, vd)) : -1;
        dtpl_put(j, "    if tqs == \"%.*s\":\n", (int)v->text_len, v->text);
        dtpl_put(j,
                 "        return " DTPL_PH
                 "%d(v, strict, path, \"type\", file) !\n",
                 ph);
    }
    dtpl_put(j, "    fail %.*s._td_member(tqtv, [", ql, Q);
    for (size_t i = 0; i < sum->items.count; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        dtpl_put(j, "%s\"%.*s\"", i == 0 ? "" : ", ", (int)v->text_len,
                 v->text);
    }
    dtpl_put(j, "], tqtp, file)\n\n\n");
}

/* The front doors every derived type shares. */
static void
td_write_doors(dtpl_t *j, int ph_in, int ph_from, int ph_dec, int ph_load)
{
    const velo_ast_node_t *d = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int sl = (int)d->text_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(v: %.*s.Toml, strict: bool = True) -> %.*s ! "
             "%.*s.TomlError:\n"
             "    \"\"\"Derived by @derive[toml]: `%.*s.from_toml`.\"\"\"\n"
             "    return " DTPL_PH "%d(v, strict, \"\", \"\", \"\") !\n\n\n",
             ph_from, ql, Q, sl, d->text, ql, Q, sl, d->text, ph_in);
    dtpl_put(j,
             "task " DTPL_PH
             "%d(text: str, strict: bool = True, file: str = \"\") -> %.*s ! "
             "%.*s.TomlError:\n"
             "    \"\"\"Derived by @derive[toml]: `toml.decode[%.*s]`.\"\"\"\n"
             "    tqv = %.*s.parse(text, file=file) !\n"
             "    return " DTPL_PH "%d(tqv, strict, \"\", \"\", file) !\n\n\n",
             ph_dec, sl, d->text, ql, Q, sl, d->text, ql, Q, ph_in);
    dtpl_put(j,
             "task " DTPL_PH
             "%d(path: str, strict: bool = True, max_bytes: int = "
             "%.*s.max_file_bytes) -> %.*s ! %.*s.TomlError:\n"
             "    \"\"\"Derived by @derive[toml]: `toml.load[%.*s]`.\"\"\"\n"
             "    tqx = %.*s._td_read(path, max_bytes) !\n"
             "    return " DTPL_PH "%d(tqx, strict, path) !\n\n\n",
             ph_load, ql, Q, sl, d->text, ql, Q, sl, d->text, ql, Q, ph_dec);
}

/* The doors `settings.load[T]` and `settings.explain[T]` of a struct whose
 * module imports settings (qualifier @p S): both layer the files, the
 * environment and the overrides (settings' `_layers`), decode the merged tree
 * once with decoder @p ph_in, and name the layer that wrote a failing key;
 * explain answers one Origin per leaf of the decoded value. */
static void
td_write_settings_doors(dtpl_t *j, const char *S, int sl, int ph_load,
                        int ph_explain, int ph_in)
{
    const velo_ast_node_t *d = j->decl;
    const char *Q = j->mq;
    int ql = (int)j->mq_len;
    const int tl = (int)d->text_len;
    for (int k = 0; k < 2; k++) {
        dtpl_put(j,
                 "task " DTPL_PH
                 "%d(app: str, *, env_prefix: str = \"\", files: List[str] = "
                 "[], overrides: List[str] = [], config_file: str = \"\", "
                 "strict: bool = True) -> ",
                 k == 0 ? ph_load : ph_explain);
        if (k == 0) {
            dtpl_put(j, "%.*s", tl, d->text);
        } else {
            dtpl_put(j, "List[%.*s.Origin]", sl, S);
        }
        dtpl_put(
            j,
            " ! %.*s.TomlError:\n"
            "    \"\"\"Derived by @derive[toml]: `settings.%s[%.*s]`.\"\"\"\n"
            "    tql = %.*s._layers(app, env_prefix, files, overrides, "
            "config_file) !\n"
            "    match " DTPL_PH "%d(tql.tree, strict, \"\", \"\", \"\"):\n"
            "        case %.*s.TomlError(tqm, tqf, tqn, tqc, tqk):\n"
            "            fail %.*s._located(tql, %.*s.TomlError(tqm, tqf, "
            "tqn, tqc, tqk))\n"
            "        case tqv:\n",
            ql, Q, k == 0 ? "load" : "explain", tl, d->text, sl, S, ph_in, ql,
            Q, sl, S, ql, Q);
        if (k == 0) {
            dtpl_put(j, "            return tqv\n\n\n");
        } else {
            dtpl_put(j,
                     "            return %.*s._origins(tql, tqv.to_toml())"
                     "\n\n\n",
                     sl, S);
        }
    }
}

/* False (and the error raised) when the module of @p sdecl imports settings
 * and names settings or toml by an alias that a settings door's parameter
 * would shadow inside the minted body. */
static bool
td_settings_aliases_ok(tc_t *tc, const velo_ast_node_t *sdecl)
{
    static const char *const kParams[] = {"app",       "env_prefix",  "files",
                                          "overrides", "config_file", "strict"};
    static const char *const kModules[] = {"settings", "toml"};
    const char *q = NULL;
    uint32_t ql = 0;
    if (!dtpl_module_qualifier(tc, sdecl->mod_id, "settings", &q, &ql)) {
        return true;
    }
    for (size_t m = 0; m < sizeof kModules / sizeof kModules[0]; m++) {
        if (!dtpl_module_qualifier(tc, sdecl->mod_id, kModules[m], &q, &ql)) {
            continue;
        }
        for (size_t p = 0; p < sizeof kParams / sizeof kParams[0]; p++) {
            if (strlen(kParams[p]) == ql &&
                memcmp(kParams[p], q, (size_t)ql) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                        "'import %s as %.*s' shadows the parameter '%s' of "
                        "'settings.load[T]'; pick another alias",
                        kModules[m], (int)ql, q, kParams[p]);
                return false;
            }
        }
    }
    return true;
}

/* The placeholders of the four tasks every derived type gets; false when
 * the table is full. */
static bool
td_doors_ph(dtpl_t *j, int ph[4])
{
    tc_t *tc = j->tc;
    const velo_ast_node_t *d = j->decl;
    ph[0] = dtpl_ph(j, td_in_lex(tc, d));
    ph[1] = dtpl_ph(j, td_from_lex(tc, d));
    ph[2] = dtpl_ph(j, td_decode_lex(tc, d));
    ph[3] = dtpl_ph(j, td_load_lex(tc, d));
    return ph[0] >= 0 && ph[1] >= 0 && ph[2] >= 0 && ph[3] >= 0;
}

/* Whether this check already injected the type's tasks. */
static bool
td_done(tc_t *tc, const velo_ast_node_t *d)
{
    const char *in = td_in_lex(tc, d);
    return in != NULL && sig_lookup_any(tc, in, (uint32_t)strlen(in)) != NULL;
}

velo_error_code_t
synthesize_toml_struct(tc_t *tc, velo_ast_node_t *sdecl)
{
    if (td_done(tc, sdecl)) {
        return VELO_SUCCESS; /* a previous check's own injection */
    }
    if (method_lookup(sdecl, "from_toml", 9) != NULL ||
        method_lookup(sdecl, "to_toml", 7) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[toml]' on '%.*s': it already declares %s — "
                "remove one",
                (int)sdecl->text_len, sdecl->text,
                method_lookup(sdecl, "from_toml", 9) != NULL ? "from_toml"
                                                             : "to_toml");
        return VELO_ERROR_LANG_TYPE;
    }
    if (velo_ast_decl_is_generic(sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[toml]' on generic struct '%.*s' is not supported",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    if (!td_settings_aliases_ok(tc, sdecl)) {
        return VELO_ERROR_LANG_TYPE;
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, sdecl, "toml", "tq")) {
        return VELO_ERROR_LANG_TYPE;
    }
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        type_t ft = tc_field_type(tc, f);
        const type_t *why = NULL;
        if (!td_type_ok(tc, &ft, f->a, &why)) {
            const bool named = why->kind == TY_STRUCT || why->kind == TY_ENUM ||
                               why->kind == TY_SUM;
            const char *hint =
                named && !td_derives(why->sdecl)
                    ? "add @derive[toml] to that type"
                    : "a scalar, a datetime type, List[T], Dict[str, T] "
                      "or a @derive[toml] type";
            tc_fail(tc, VELO_ERROR_LANG_TYPE, f,
                    "'@derive[toml]' on '%.*s': field '%.*s' of type %s has no "
                    "TOML form (%s)",
                    (int)sdecl->text_len, sdecl->text, (int)f->text_len,
                    f->text, tn(*why), hint);
            return VELO_ERROR_LANG_TYPE;
        }
        const velo_ast_node_t *empty = td_empty_table_struct(tc, f, &ft);
        const int reach = empty == NULL    ? 0
                          : empty == sdecl ? 1
                                           : td_reaches(tc, sdecl, empty);
        if (reach < 0) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, f, "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        if (reach > 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, f,
                    "'@derive[toml]' on '%.*s': field '%.*s' reaches '%.*s' "
                    "again, so an absent table would never end; add a "
                    "default or `| None`",
                    (int)sdecl->text_len, sdecl->text, (int)f->text_len,
                    f->text, (int)sdecl->text_len, sdecl->text);
            return VELO_ERROR_LANG_TYPE;
        }
    }
    int ph[4];
    bool minted = td_doors_ph(&j, ph);
    int ph_enc = dtpl_ph(&j, td_enc_lex(tc, sdecl));
    int ph_upd = dtpl_ph(&j, td_upd_lex(tc, sdecl));
    minted = minted && ph_enc >= 0 && ph_upd >= 0;
    int *ph_def = calloc(sdecl->items.count + 1, sizeof *ph_def);
    if (ph_def == NULL) {
        j.oom = true;
    }
    for (size_t i = 0; ph_def != NULL && i < sdecl->items.count; i++) {
        if (sdecl->items.items[i]->b != NULL) {
            ph_def[i] = dtpl_ph(&j, td_def_lex(tc, sdecl, i));
            minted = minted && ph_def[i] >= 0;
        }
    }
    dtpl_put(&j, "\"\"\"Derived by @derive[toml].\"\"\"\n\n\n");
    if (ph_def != NULL) {
        td_write_in_task(&j, ph[0], ph_def, sdecl->items.count);
        td_write_def_tasks(&j, ph_def, sdecl->items.count);
    }
    td_write_doors(&j, ph[0], ph[1], ph[2], ph[3]);
    td_write_enc_task(&j, ph_enc, -1);
    td_write_update_task(&j, ph_upd, ph[0], -1);
    td_write_to_toml(&j);
    const char *S = NULL;
    uint32_t sl = 0;
    if (dtpl_module_qualifier(tc, sdecl->mod_id, "settings", &S, &sl)) {
        int ph_sl = dtpl_ph(&j, td_sload_lex(tc, sdecl));
        int ph_se = dtpl_ph(&j, td_sexplain_lex(tc, sdecl));
        minted = minted && ph_sl >= 0 && ph_se >= 0;
        td_write_settings_doors(&j, S, (int)sl, ph_sl, ph_se, ph[0]);
    }
    free(ph_def);
    return dtpl_finish(&j, minted);
}

velo_error_code_t
synthesize_toml_enum(tc_t *tc, velo_ast_node_t *edecl, uint32_t mask)
{
    if (td_done(tc, edecl)) {
        return VELO_SUCCESS; /* a previous check's own injection */
    }
    if (method_lookup(edecl, "to_toml", 7) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, edecl,
                "'@derive[toml]' on '%.*s': it already declares to_toml — "
                "remove one",
                (int)edecl->text_len, edecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    if ((mask & VELO_LANG_META_ENUM_FLAGS) != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, edecl,
                "'@derive[toml]' on '@flags' enum '%.*s' is not supported: a "
                "combination of flags has no member name to read",
                (int)edecl->text_len, edecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, edecl, "toml", "tq")) {
        return VELO_ERROR_LANG_TYPE;
    }
    j.str_enum = (mask & VELO_LANG_META_DERIVE_STR) != 0;
    int ph[4];
    bool minted = td_doors_ph(&j, ph);
    dtpl_put(&j, "\"\"\"Derived by @derive[toml].\"\"\"\n\n\n");
    td_write_enum_in_task(&j, ph[0]);
    td_write_doors(&j, ph[0], ph[1], ph[2], ph[3]);
    td_write_enum_to_toml(&j);
    return dtpl_finish(&j, minted);
}

velo_error_code_t
synthesize_toml_sum(tc_t *tc, velo_ast_node_t *sumdecl)
{
    if (td_done(tc, sumdecl)) {
        return VELO_SUCCESS; /* a previous check's own injection */
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, sumdecl, "toml", "tq")) {
        return VELO_ERROR_LANG_TYPE;
    }
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(tc, sumdecl, v);
        if (vd == NULL || !td_derives(vd)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, v->a != NULL ? sumdecl : v,
                    "'@derive[toml]' on sum type '%.*s': variant '%.*s' has "
                    "no TOML form (add @derive[toml] to it)",
                    (int)sumdecl->text_len, sumdecl->text, (int)v->text_len,
                    v->text);
            return VELO_ERROR_LANG_TYPE;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *u = sumdecl->items.items[k];
            if (u->text_len == v->text_len &&
                memcmp(u->text, v->text, v->text_len) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sumdecl,
                        "'@derive[toml]' on sum type '%.*s': two variants "
                        "are spelled '%.*s' and would share one tag",
                        (int)sumdecl->text_len, sumdecl->text, (int)v->text_len,
                        v->text);
                return VELO_ERROR_LANG_TYPE;
            }
        }
    }
    int ph[4];
    bool minted = td_doors_ph(&j, ph);
    int ph_out = dtpl_ph(&j, td_out_lex(tc, sumdecl));
    int ph_enc = dtpl_ph(&j, td_enc_lex(tc, sumdecl));
    int ph_upd = dtpl_ph(&j, td_upd_lex(tc, sumdecl));
    minted = minted && ph_out >= 0 && ph_enc >= 0 && ph_upd >= 0;
    dtpl_put(&j, "\"\"\"Derived by @derive[toml].\"\"\"\n\n\n");
    td_write_sum_in_task(&j, ph[0]);
    td_write_doors(&j, ph[0], ph[1], ph[2], ph[3]);
    td_write_sum_out_task(&j, ph_out);
    td_write_enc_task(&j, ph_enc, ph_out);
    td_write_update_task(&j, ph_upd, ph[0], ph_out);
    return dtpl_finish(&j, minted);
}

/* ---- the call sites ------------------------------------------------------ */

const velo_ast_node_t *
toml_from_target(tc_t *tc, const velo_ast_node_t *callee)
{
    if (callee->kind != VELO_AST_ATTR || callee->text_len != 9 ||
        memcmp(callee->text, "from_toml", 9) != 0) {
        return NULL;
    }
    const velo_ast_node_t *sd = dtpl_named_type(tc, callee->a);
    if (sd == NULL || (sd->kind != VELO_AST_SUM_DECL &&
                       method_lookup(sd, "from_toml", 9) != NULL)) {
        return NULL;
    }
    return sd;
}

type_t
check_toml_from_call(tc_t *tc, const velo_ast_node_t *node,
                     velo_ast_node_t *callee, const velo_ast_node_t *sd)
{
    return dtpl_call_minted(tc, node, callee, sd, td_from_lex(tc, sd),
                            "'from_toml'", "toml", VELO_LANG_META_DERIVE_TOML);
}

const velo_ast_node_t *
toml_door_target(tc_t *tc, const velo_ast_node_t *callee, int *door)
{
    const velo_ast_node_t *ty =
        dtpl_index_door(tc, callee, "toml", "decode", 6);
    *door = TOML_DOOR_DECODE;
    if (ty == NULL) {
        ty = dtpl_index_door(tc, callee, "toml", "load", 4);
        *door = TOML_DOOR_LOAD;
    }
    if (ty == NULL) {
        ty = dtpl_index_door(tc, callee, "toml", "update", 6);
        *door = TOML_DOOR_UPDATE;
    }
    if (ty == NULL) {
        ty = dtpl_index_door(tc, callee, "settings", "load", 4);
        *door = TOML_DOOR_SETTINGS_LOAD;
    }
    if (ty == NULL) {
        ty = dtpl_index_door(tc, callee, "settings", "explain", 7);
        *door = TOML_DOOR_SETTINGS_EXPLAIN;
    }
    return ty;
}

/* Whether @p arg, the value of `toml.update[T](doc, x)`, is a T (or a
 * variant of sum T); else fails naming the call, not the minted task. Checked
 * again by the minted call's own check: checking an expression twice stays
 * idempotent. */
static bool
td_update_value_ok(tc_t *tc, const velo_ast_node_t *sd,
                   const velo_ast_node_t *arg)
{
    type_t at = check_expr(tc, arg);
    if (tc->failed) {
        return false;
    }
    if ((at.kind == TY_STRUCT || at.kind == TY_SUM) && at.sdecl == sd) {
        return true;
    }
    if (at.kind == TY_STRUCT && sd->kind == VELO_AST_SUM_DECL) {
        for (size_t i = 0; i < sd->items.count; i++) {
            if (dtpl_variant_decl(tc, sd, sd->items.items[i]) == at.sdecl) {
                return true;
            }
        }
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
            "'toml.update[T]' needs a value of T ('%.*s'), got %s",
            (int)sd->text_len, sd->text, tn(at));
    return false;
}

type_t
check_toml_door_call(tc_t *tc, const velo_ast_node_t *node,
                     velo_ast_node_t *callee, const velo_ast_node_t *tyexpr,
                     int door)
{
    const char *what = door == TOML_DOOR_LOAD            ? "'toml.load[T]'"
                       : door == TOML_DOOR_UPDATE        ? "'toml.update[T]'"
                       : door == TOML_DOOR_SETTINGS_LOAD ? "'settings.load[T]'"
                       : door == TOML_DOOR_SETTINGS_EXPLAIN
                           ? "'settings.explain[T]'"
                           : "'toml.decode[T]'";
    const velo_ast_node_t *sd = dtpl_named_type(tc, tyexpr);
    if (sd == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, tyexpr,
                "%s needs a @derive[toml] type for T", what);
        return scalar(TY_ANY);
    }
    if (door == TOML_DOOR_SETTINGS_LOAD || door == TOML_DOOR_SETTINGS_EXPLAIN) {
        /* Settings are a table of fields: the doors are minted on a struct
         * whose module imports settings. */
        const char *q = NULL;
        uint32_t ql = 0;
        if (sd->kind != VELO_AST_STRUCT_DECL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, tyexpr,
                    "%s needs a @derive[toml] struct for T, got '%.*s'", what,
                    (int)sd->text_len, sd->text);
            return scalar(TY_ANY);
        }
        if (td_derives(sd) &&
            !dtpl_module_qualifier(tc, sd->mod_id, "settings", &q, &ql)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, tyexpr,
                    "%s needs 'import settings' in the module that declares "
                    "'%.*s'",
                    what, (int)sd->text_len, sd->text);
            return scalar(TY_ANY);
        }
        return dtpl_call_minted(tc, node, callee, sd,
                                door == TOML_DOOR_SETTINGS_LOAD
                                    ? td_sload_lex(tc, sd)
                                    : td_sexplain_lex(tc, sd),
                                what, "toml", VELO_LANG_META_DERIVE_TOML);
    }
    if (door == TOML_DOOR_UPDATE) {
        /* A document is a table: an enum has no update. */
        if (sd->kind == VELO_AST_ENUM_DECL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, tyexpr,
                    "%s needs a @derive[toml] struct or sum type for T (a "
                    "document is a table), got enum '%.*s'",
                    what, (int)sd->text_len, sd->text);
            return scalar(TY_ANY);
        }
        if (td_derives(sd) && node->items.count == 2 &&
            !td_update_value_ok(tc, sd, node->items.items[1])) {
            return scalar(TY_ANY);
        }
        return dtpl_call_minted(tc, node, callee, sd, td_upd_lex(tc, sd), what,
                                "toml", VELO_LANG_META_DERIVE_TOML);
    }
    return dtpl_call_minted(tc, node, callee, sd,
                            door == TOML_DOOR_LOAD ? td_load_lex(tc, sd)
                                                   : td_decode_lex(tc, sd),
                            what, "toml", VELO_LANG_META_DERIVE_TOML);
}

bool
toml_encode_target(tc_t *tc, const velo_ast_node_t *callee)
{
    if (callee->kind == VELO_AST_INDEX) {
        return callee->b != NULL && callee->items.count == 0 &&
               dtpl_is_module_member(tc, callee->a, "toml", "encode", 6);
    }
    return dtpl_is_module_member(tc, callee, "toml", "encode", 6);
}

/* `toml.encode(v)` / `toml.encode[T](v)`: v must be a value of a
 * `@derive[toml]` struct or sum (T's, when named; a document is a table, so
 * an enum is refused), checked here so the error names the call; the callee
 * is then rewritten into that type's minted encoder. */
type_t
check_toml_encode_call(tc_t *tc, const velo_ast_node_t *node,
                       velo_ast_node_t *callee)
{
    const velo_ast_node_t *named = NULL;
    if (callee->kind == VELO_AST_INDEX) {
        named = dtpl_named_type(tc, callee->b);
        if (named == NULL || !td_derives(named) ||
            named->kind == VELO_AST_ENUM_DECL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee->b,
                    "'toml.encode[T]' needs a @derive[toml] struct or sum "
                    "type for T");
            return scalar(TY_ANY);
        }
    }
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'toml.encode' takes exactly one argument, got %zu",
                node->items.count);
        return scalar(TY_ANY);
    }
    /* Checked again by check_task_sig_call after the rewrite: checking an
     * expression twice must stay idempotent. */
    type_t at = check_expr(tc, node->items.items[0]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *target = at.sdecl;
    if (named != NULL && at.kind == TY_STRUCT &&
        named->kind == VELO_AST_SUM_DECL) {
        for (size_t i = 0; i < named->items.count; i++) {
            if (dtpl_variant_decl(tc, named, named->items.items[i]) ==
                at.sdecl) {
                target = named; /* a variant, encoded as the sum (tagged) */
            }
        }
    }
    if ((at.kind != TY_STRUCT && at.kind != TY_SUM) ||
        td_datetime_kind(tc, at.sdecl) != NULL || !td_derives(at.sdecl) ||
        (named != NULL && target != named)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "'toml.encode' needs a value of a @derive[toml] struct or sum "
                "type%s%.*s (a document is a table), got %s",
                named != NULL ? " " : "",
                named != NULL ? (int)named->text_len : 0,
                named != NULL ? named->text : "", tn(at));
        return scalar(TY_ANY);
    }
    return dtpl_call_minted(tc, node, callee, target, td_enc_lex(tc, target),
                            "'toml.encode'", "toml",
                            VELO_LANG_META_DERIVE_TOML);
}

bool
toml_sum_to_toml_target(const velo_ast_node_t *callee, type_t recv)
{
    return callee->kind == VELO_AST_ATTR && callee->text_len == 7 &&
           memcmp(callee->text, "to_toml", 7) == 0 && recv.kind == TY_SUM &&
           td_derives(recv.sdecl);
}

/* `x.to_toml()` on a sum: the call becomes `<S>___I___tomlout<mod>(x)`, the
 * receiver its one argument. */
type_t
check_toml_sum_to_toml_call(tc_t *tc, const velo_ast_node_t *node,
                            velo_ast_node_t *callee, type_t recv)
{
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'to_toml' takes no arguments, got %zu", node->items.count);
        return scalar(TY_ANY);
    }
    const char *minted = td_out_lex(tc, recv.sdecl);
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    const uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal error: sum type '%.*s' has no derived encoder",
                (int)recv.sdecl->text_len, recv.sdecl->text);
        return scalar(TY_ANY);
    }
    /* No tc->quiet guard: the rewrite fires only on a receiver already known
     * to be a derived sum, which a later pass would rewrite the same way. */
    velo_ast_node_t *call = (velo_ast_node_t *)node;
    if (!ast_items_append(&call->items, callee->a)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    callee->a = NULL;
    callee->kind = VELO_AST_IDENT;
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1;
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}
