/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_json.c
 * @brief Checker: `@derive[json]` on a struct, an enum or a sum type, and its
 *        call sites `T.from_json(v, strict=False)`,
 *        `json.decode[T](text, strict=False)`, `json.encode(v)` and
 *        `x.to_json()`.
 *
 * A derived type gets five hidden tasks and its Json encoder:
 *
 *     task <T>___I___jsonin<mod>(v: json.Json, strict: bool, path: str,
 *                                tag: str)
 *         -> T ! json.JsonPathError         the decoder, at a JSON path; a
 *                                           sum's variant is decoded with its
 *                                           tag key ("type") known
 *     task <T>___I___fromjson<mod>(v: json.Json, strict: bool = False)
 *         -> T ! json.JsonPathError         what `T.from_json` calls
 *     task <T>___I___decode<mod>(text: str, strict: bool = False)
 *         -> T ! json.JsonError | json.JsonPathError
 *                                           what `json.decode[T]` calls
 *     task <T>___I___encode<mod>(v: T) -> str
 *                                           what `json.encode(v)` calls
 *     task <T>___I___jsonw<mod>(mut djw: List[str], v: T) -> None
 *                                           appends v's JSON text: encode
 *                                           builds no Json tree
 *     def to_json(self) -> json.Json        the Json encoder of a struct or
 *                                           an enum (an enum encodes as its
 *                                           member's name)
 *     task <S>___I___jsonout<mod>(v: S) -> json.Json
 *                                           a sum's Json encoder (a sum has no
 *                                           methods: `x.to_json()` on a sum
 *                                           is rewritten into a call of it)
 *
 * A sum's JSON form is its variant's object with the tag member "type" first,
 * naming the variant; every variant must itself be `@derive[json]`.
 *
 * The bodies are written as velo source through the shared template
 * (typecheck_derive_tpl.h). They call json's private `_dj_*` / `_ej_*` tasks,
 * `_escape_str` and `_bool_text`: that is their contract with json.velo,
 * which a derived body may reach (check_call's module-member arm).
 *
 * The type's module must import json (`import json`, any alias): the template
 * names json's types through that import, as the user's own code does.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/meta.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_derive_tpl.h"
#include "velo/lang/typecheck_internal.h"

/* Whether struct, enum or sum @p d carries `@derive[json]`. */
static bool
jd_derives(const velo_ast_node_t *d)
{
    return dtpl_derives(d, VELO_LANG_META_DERIVE_JSON);
}

/* The decoder task's minted name for type @p sd. One spelling per role:
 * the mint and every caller read these. */
static const char *
jd_in_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "jsonin");
}

static const char *
jd_from_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "fromjson");
}

static const char *
jd_decode_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "decode");
}

/* The task that builds field @p field's declared default. */
static const char *
jd_def_lex(tc_t *tc, const velo_ast_node_t *sd, size_t field)
{
    char role[32];
    (void)snprintf(role, sizeof role, "jsondef%zu", field);
    return derived_task_lex(tc, sd, role);
}

static const char *
jd_encode_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "encode");
}

static const char *
jd_out_lex(tc_t *tc, const velo_ast_node_t *sumdecl)
{
    return derived_task_lex(tc, sumdecl, "jsonout");
}

static const char *
jd_w_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "jsonw");
}

/* Whether field type @p t (annotated @p ann) has a JSON form; on false,
 * @p why names the part that has none. */
static bool
jd_type_ok(const type_t *t, const velo_ast_node_t *ann, const type_t **why)
{
    *why = t;
    if (t->kind == TY_OPTIONAL && t->elem != NULL && ann != NULL &&
        ann->kind == VELO_AST_OPTIONAL_TYPE) {
        /* missing / null <-> None, else the payload's form */
        return jd_type_ok(t->elem, ann->a, why);
    }
    if (ann != NULL && ann->kind == VELO_AST_OPTIONAL_TYPE) {
        /* `Pt | None` IS `Pt`: a struct is already nullable */
        return jd_type_ok(t, ann->a, why);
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
        return jd_derives(t->sdecl) && !velo_ast_decl_is_generic(t->sdecl);
    case TY_ENUM:
    case TY_SUM:
        return jd_derives(t->sdecl);
    case TY_LIST:
        return t->elem != NULL && ann->items.count == 1 &&
               jd_type_ok(t->elem, ann->items.items[0], why);
    case TY_DICT:
        return t->elem != NULL && t->key != NULL && t->key->kind == TY_STRING &&
               t->key->refine == NULL && ann->items.count == 2 &&
               jd_type_ok(t->elem, ann->items.items[1], why);
    default:
        return false;
    }
}

/* ---- the decoder --------------------------------------------------------
 *
 * jd_decode writes the statements that bind local `dj<n>` (returned) to the
 * value of JSON expression @p w (a local's name) at path expression @p path,
 * for type @p t. A struct-typed, sum-typed or `T | None` value is nullable: a
 * missing member or a JSON null decodes to None. */
static int
jd_decode(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann, const char *w,
          const char *path, int depth)
{
    int d = j->tmp++;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    switch (t->kind) {
    case TY_OPTIONAL: {
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: ", d);
        dtpl_type(j, ann);
        dtpl_put(j, " = None\n");
        dtpl_indent(j, depth);
        dtpl_put(j, "if not %.*s._dj_absent(%s):\n", jl, J, w);
        int x = jd_decode(j, t->elem, ann->a, w, path, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d = dj%d\n", d, x);
        return d;
    }
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING: {
        const char *fn = t->kind == TY_INT     ? "int"
                         : t->kind == TY_FLOAT ? "float"
                         : t->kind == TY_BOOL  ? "bool"
                                               : "str";
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s._dj_%s(%s, %s) !\n", d, jl, J, fn, w, path);
        return d;
    }
    case TY_ENUM: {
        int ph = dtpl_ph(j, jd_in_lex(j->tc, t->sdecl));
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = " DTPL_PH "%d(%s, strict, %s, \"\") !\n", d, ph, w,
                 path);
        return d;
    }
    case TY_STRUCT:
    case TY_SUM: {
        int ph = dtpl_ph(j, jd_in_lex(j->tc, t->sdecl));
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: ", d);
        dtpl_type(j, ann);
        dtpl_put(j, " = None\n");
        dtpl_indent(j, depth);
        dtpl_put(j, "if not %.*s._dj_absent(%s):\n", jl, J, w);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d = " DTPL_PH "%d(%s, strict, %s, \"\") !\n", d, ph, w,
                 path);
        return d;
    }
    case TY_LIST: {
        int a = j->tmp++;
        int i = j->tmp++;
        int e = j->tmp++;
        char ew[32];
        char ep[96];
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s._dj_arr(%s, %s) !\n", a, jl, J, w, path);
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: ", d);
        dtpl_type(j, ann);
        dtpl_put(j, " = []\n");
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: int = 0\n", i);
        dtpl_indent(j, depth);
        dtpl_put(j, "for dj%d in dj%d:\n", e, a);
        (void)snprintf(ew, sizeof ew, "dj%d", e);
        (void)snprintf(ep, sizeof ep, "%s + \"[\" + str(dj%d) + \"]\"", path,
                       i);
        /* Only the element's own path is composed per element; the parent's
         * stays the expression it was. */
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%dp = %s\n", e, ep);
        (void)snprintf(ep, sizeof ep, "dj%dp", e);
        int x = jd_decode(j, t->elem, ann->items.items[0], ew, ep, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d.append(dj%d)\n", d, x);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d += 1\n", i);
        return d;
    }
    case TY_DICT: {
        int o = j->tmp++;
        int e = j->tmp++;
        char ew[32];
        char ep[48];
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s._dj_obj(%s, %s) !\n", o, jl, J, w, path);
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: ", d);
        dtpl_type(j, ann);
        dtpl_put(j, " = {}\n");
        dtpl_indent(j, depth);
        dtpl_put(j, "for dj%d in dj%d:\n", e, o);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%dv = dj%d.value\n", e, e);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%dp = %.*s._dj_key_path(%s, dj%d.key)\n", e, jl, J, path,
                 e);
        (void)snprintf(ew, sizeof ew, "dj%dv", e);
        (void)snprintf(ep, sizeof ep, "dj%dp", e);
        int x = jd_decode(j, t->elem, ann->items.items[1], ew, ep, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d[dj%d.key] = dj%d\n", d, e, x);
        return d;
    }
    default:
        j->oom = true; /* unreachable: jd_type_ok vetted every field */
        return d;
    }
}

/* The head of decoder task @p ph_in for the type being derived. */
static void
jd_write_in_head(dtpl_t *j, int ph_in)
{
    const velo_ast_node_t *d = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    dtpl_put(j,
             "task " DTPL_PH
             "%d(v: %.*s.Json, strict: bool, path: str, tag: str) "
             "-> %.*s ! %.*s.JsonPathError:\n",
             ph_in, jl, J, (int)d->text_len, d->text, jl, J);
    dtpl_put(j,
             "    \"\"\"Derived by @derive[json]: decode at a path.\"\"\"\n");
}

/* The decoder task of a struct: check the object, the strict rule, each
 * field, then construct. */
static void
jd_write_in_task(dtpl_t *j, int ph_in, const int *ph_def, size_t n_def)
{
    const velo_ast_node_t *sd = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    jd_write_in_head(j, ph_in);
    dtpl_put(j, "    djes = %.*s._dj_obj(v, path) !\n", jl, J);
    dtpl_put(j, "    if strict:\n");
    dtpl_put(j, "        %.*s._dj_known(djes, [", jl, J);
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        dtpl_put(j, "%s\"%.*s\"", i == 0 ? "" : ", ", (int)f->text_len,
                 f->text);
    }
    dtpl_put(j, "%s, tag, path) !\n",
             sd->items.count == 0 ? "\"\"][0:0]" : "]");
    int *vars = calloc(sd->items.count + 1, sizeof *vars);
    if (vars == NULL) {
        j->oom = true;
        return;
    }
    for (size_t i = 0; i < sd->items.count && i < n_def && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        type_t ft = tc_field_type(j->tc, f);
        int w = j->tmp++;
        char wn[32];
        char pn[32];
        (void)snprintf(wn, sizeof wn, "dj%d", w);
        (void)snprintf(pn, sizeof pn, "dj%dp", w);
        dtpl_put(j, "    dj%dp = path + \".%.*s\"\n", w, (int)f->text_len,
                 f->text);
        if (f->b != NULL) {
            /* A member that is ABSENT takes the field's declared default
             * (built only then); a present one, a JSON null included,
             * decodes as it does for a field without one. */
            dtpl_put(j, "    dj%d = %.*s._dj_member(djes, \"%.*s\")\n", w, jl,
                     J, (int)f->text_len, f->text);
            dtpl_put(j, "    mut djf%zu: ", i);
            dtpl_type(j, f->a);
            dtpl_put(j, "\n    if dj%d == None:\n", w);
            dtpl_put(j, "        djf%zu = " DTPL_PH "%d()\n", i, ph_def[i]);
            dtpl_put(j, "    else:\n");
            int x = jd_decode(j, &ft, f->a, wn, pn, 2);
            dtpl_put(j, "        djf%zu = dj%d\n", i, x);
            vars[i] = -1 - (int)i;
            continue;
        }
        if (ft.kind == TY_STRUCT || ft.kind == TY_SUM ||
            ft.kind == TY_OPTIONAL) {
            dtpl_put(j, "    dj%d = %.*s._dj_member(djes, \"%.*s\")\n", w, jl,
                     J, (int)f->text_len, f->text);
        } else {
            dtpl_put(j, "    dj%d = %.*s._dj_req(djes, \"%.*s\", path) !\n", w,
                     jl, J, (int)f->text_len, f->text);
        }
        vars[i] = jd_decode(j, &ft, f->a, wn, pn, 1);
    }
    dtpl_put(j, "    return %.*s(", (int)sd->text_len, sd->text);
    for (size_t i = 0; i < sd->items.count; i++) {
        if (vars[i] < 0) {
            dtpl_put(j, "%sdjf%zu", i == 0 ? "" : ", ", i);
        } else {
            dtpl_put(j, "%sdj%d", i == 0 ? "" : ", ", vars[i]);
        }
    }
    dtpl_put(j, ")\n\n\n");
    free(vars);
}

/* One task per defaulted field of the struct: its declared default, built
 * only when the member is absent. */
static void
jd_write_def_tasks(dtpl_t *j, const int *ph_def, size_t n_def)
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
                 ":\n    \"\"\"Derived by @derive[json]: the default of "
                 "'%.*s'.\"\"\"\n    return " DTPL_EX "%d\n\n\n",
                 (int)f->text_len, f->text, ex);
    }
}

/* ---- the encoder --------------------------------------------------------
 *
 * jd_encode writes the statements that bind local `dj<n>` (returned) to the
 * Json form of expression @p s of type @p t. */
static int
jd_encode(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann, const char *s,
          int depth)
{
    int d = j->tmp++;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    switch (t->kind) {
    case TY_OPTIONAL: {
        /* bound to a local: only a local's None test narrows */
        int v = j->tmp++;
        char vn[32];
        (void)snprintf(vn, sizeof vn, "dj%d", v);
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %s\n", v, s);
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: %.*s.Json = %.*s.JNull()\n", d, jl, J, jl, J);
        dtpl_indent(j, depth);
        dtpl_put(j, "if dj%d is not None:\n", v);
        int x = jd_encode(j, t->elem, ann->a, vn, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d = dj%d\n", d, x);
        return d;
    }
    case TY_INT:
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s.JNum(str(%s))\n", d, jl, J, s);
        return d;
    case TY_FLOAT:
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s._ej_float(%s)\n", d, jl, J, s);
        return d;
    case TY_BOOL:
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s.JBool(%s)\n", d, jl, J, s);
        return d;
    case TY_STRING:
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s.JStr(%s)\n", d, jl, J, s);
        return d;
    case TY_ENUM:
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %s.to_json()\n", d, s);
        return d;
    case TY_STRUCT:
    case TY_SUM:
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: %.*s.Json = %.*s.JNull()\n", d, jl, J, jl, J);
        dtpl_indent(j, depth);
        dtpl_put(j, "if %s != None:\n", s);
        dtpl_indent(j, depth + 1);
        if (t->kind == TY_SUM) {
            int ph = dtpl_ph(j, jd_out_lex(j->tc, t->sdecl));
            dtpl_put(j, "dj%d = " DTPL_PH "%d(%s)\n", d, ph, s);
        } else {
            dtpl_put(j, "dj%d = %s.to_json()\n", d, s);
        }
        return d;
    case TY_LIST: {
        int l = j->tmp++;
        int e = j->tmp++;
        char en[32];
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: List[%.*s.Json] = []\n", l, jl, J);
        dtpl_indent(j, depth);
        dtpl_put(j, "for dj%d in %s:\n", e, s);
        (void)snprintf(en, sizeof en, "dj%d", e);
        int x = jd_encode(j, t->elem, ann->items.items[0], en, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d.append(dj%d)\n", l, x);
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s.JArr(dj%d)\n", d, jl, J, l);
        return d;
    }
    case TY_DICT: {
        int l = j->tmp++;
        int k = j->tmp++;
        char vn[64];
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: List[%.*s.JEntry] = []\n", l, jl, J);
        dtpl_indent(j, depth);
        dtpl_put(j, "for dj%d in %s:\n", k, s);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%dv = %s[dj%d]\n", k, s, k);
        (void)snprintf(vn, sizeof vn, "dj%dv", k);
        int x = jd_encode(j, t->elem, ann->items.items[1], vn, depth + 1);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d.append(%.*s.JEntry(dj%d, dj%d))\n", l, jl, J, k, x);
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %.*s.JObj(dj%d)\n", d, jl, J, l);
        return d;
    }
    default:
        j->oom = true; /* unreachable: jd_type_ok vetted every field */
        return d;
    }
}

/* `to_json`, inside a `struct <T>:` wrapper the graft unwraps. */
static void
jd_write_to_json(dtpl_t *j)
{
    const velo_ast_node_t *sd = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    dtpl_put(j, "struct %.*s:\n", (int)sd->text_len, sd->text);
    dtpl_put(j, "    def to_json(self) -> %.*s.Json:\n", jl, J);
    dtpl_put(j, "        \"\"\"Derived by @derive[json]: this value as a Json "
                "tree.\"\"\"\n");
    dtpl_put(j, "        mut djout: List[%.*s.JEntry] = []\n", jl, J);
    for (size_t i = 0; i < sd->items.count && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        type_t ft = tc_field_type(j->tc, f);
        char *sn = dtpl_field_expr(j, "self", f);
        if (sn == NULL) {
            return;
        }
        int x = jd_encode(j, &ft, f->a, sn, 2);
        free(sn);
        dtpl_put(j, "        djout.append(%.*s.JEntry(\"%.*s\", dj%d))\n", jl,
                 J, (int)f->text_len, f->text, x);
    }
    dtpl_put(j, "        return %.*s.JObj(djout)\n", jl, J);
}

/* `to_json` of an enum, inside a `struct <E>:` wrapper the graft unwraps: the
 * member's JSON string (dtpl_member_text). An alias encodes as the first member
 * with its value. */
static void
jd_write_enum_to_json(dtpl_t *j)
{
    const velo_ast_node_t *ed = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    const int el = (int)ed->text_len;
    dtpl_put(j, "struct %.*s:\n", el, ed->text);
    dtpl_put(j, "    def to_json(self) -> %.*s.Json:\n", jl, J);
    dtpl_put(j, "        \"\"\"Derived by @derive[json]: this member's name as "
                "a Json string.\"\"\"\n");
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "        if self == %.*s.%.*s:\n", el, ed->text,
                 (int)m->text_len, m->text);
        dtpl_put(j, "            return %.*s.JStr(", jl, J);
        dtpl_member_text(j, m);
        dtpl_put(j, ")\n");
    }
    dtpl_put(j, "        return %.*s.JNull()\n", jl, J);
}

/* The decoder task of an enum: a JSON string naming a member. */
static void
jd_write_enum_in_task(dtpl_t *j, int ph_in)
{
    const velo_ast_node_t *ed = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    const int el = (int)ed->text_len;
    jd_write_in_head(j, ph_in);
    dtpl_put(j, "    djs = %.*s._dj_str(v, path) !\n", jl, J);
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "    if djs == ");
        dtpl_member_text(j, m);
        dtpl_put(j, ":\n");
        dtpl_put(j, "        return %.*s.%.*s\n", el, ed->text,
                 (int)m->text_len, m->text);
    }
    dtpl_put(j,
             "    fail %.*s.JsonPathError(f\"unknown member {djs} of %.*s at "
             "{path}\", path)\n\n\n",
             jl, J, el, ed->text);
}

/* The decoder task of a sum: the tag member "type" picks the variant, whose
 * own decoder reads the object with the tag known. No field can share the
 * tag's name: `type` is a keyword. */
static void
jd_write_sum_in_task(dtpl_t *j, int ph_in)
{
    const velo_ast_node_t *sum = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    jd_write_in_head(j, ph_in);
    dtpl_put(j, "    djes = %.*s._dj_obj(v, path) !\n", jl, J);
    dtpl_put(j, "    djtp = path + \".type\"\n");
    dtpl_put(j, "    djtv = %.*s._dj_req(djes, \"type\", path) !\n", jl, J);
    dtpl_put(j, "    djt = %.*s._dj_str(djtv, djtp) !\n", jl, J);
    for (size_t i = 0; i < sum->items.count && !j->oom; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(j->tc, sum, v);
        int ph = vd != NULL ? dtpl_ph(j, jd_in_lex(j->tc, vd)) : -1;
        dtpl_put(j, "    if djt == \"%.*s\":\n", (int)v->text_len, v->text);
        dtpl_put(j,
                 "        return " DTPL_PH "%d(v, strict, path, \"type\") !\n",
                 ph);
    }
    dtpl_put(j,
             "    fail %.*s.JsonPathError(f\"unknown variant {djt} of %.*s at "
             "{djtp}\", djtp)\n\n\n",
             jl, J, (int)sum->text_len, sum->text);
}

/* The encoder task of a sum: a match over the variants, each destructured
 * into its fields and written as an object whose first member is the tag. */
static void
jd_write_sum_out_task(dtpl_t *j, int ph_out)
{
    const velo_ast_node_t *sum = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    dtpl_put(j, "task " DTPL_PH "%d(v: %.*s) -> %.*s.Json:\n", ph_out,
             (int)sum->text_len, sum->text, jl, J);
    dtpl_put(j, "    \"\"\"Derived by @derive[json]: this value as a Json "
                "tree.\"\"\"\n");
    dtpl_put(j, "    match v:\n");
    for (size_t i = 0; i < sum->items.count && !j->oom; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(j->tc, sum, v);
        if (vd == NULL) {
            j->oom = true; /* unreachable: synthesize_json_sum resolved it */
            return;
        }
        int base = j->tmp;
        j->tmp += (int)vd->items.count;
        dtpl_put_variant_case(j, v);
        for (size_t k = 0; k < vd->items.count; k++) {
            dtpl_put(j, "%sdj%d", k == 0 ? "" : ", ", base + (int)k);
        }
        dtpl_put(j, "):\n");
        dtpl_put(j, "            mut djout: List[%.*s.JEntry] = []\n", jl, J);
        dtpl_put(j,
                 "            djout.append(%.*s.JEntry(\"type\", "
                 "%.*s.JStr(\"%.*s\")))\n",
                 jl, J, jl, J, (int)v->text_len, v->text);
        for (size_t k = 0; k < vd->items.count && !j->oom; k++) {
            const velo_ast_node_t *f = vd->items.items[k];
            type_t ft = tc_field_type(j->tc, f);
            char sn[32];
            (void)snprintf(sn, sizeof sn, "dj%d", base + (int)k);
            int x = jd_encode(j, &ft, f->a, sn, 3);
            dtpl_put(j,
                     "            djout.append(%.*s.JEntry(\"%.*s\", dj%d))\n",
                     jl, J, (int)f->text_len, f->text, x);
        }
        dtpl_put(j, "            return %.*s.JObj(djout)\n", jl, J);
    }
    dtpl_put(j, "        case _:\n");
    dtpl_put(j, "            return %.*s.JNull()\n\n\n", jl, J);
}

/* The front doors every derived type shares: `T.from_json`, `json.decode[T]`
 * and `json.encode`, which writes through the type's writer task @p ph_w. */
static void
jd_write_doors(dtpl_t *j, int ph_in, int ph_from, int ph_dec, int ph_enc,
               int ph_w)
{
    const velo_ast_node_t *d = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    const int sl = (int)d->text_len;
    dtpl_put(j,
             "task " DTPL_PH "%d(v: %.*s.Json, strict: bool = False) -> %.*s ! "
             "%.*s.JsonPathError:\n"
             "    \"\"\"Derived by @derive[json]: `%.*s.from_json`.\"\"\"\n"
             "    return " DTPL_PH "%d(v, strict, \"$\", \"\") !\n\n\n",
             ph_from, jl, J, sl, d->text, jl, J, sl, d->text, ph_in);
    dtpl_put(j,
             "task " DTPL_PH "%d(text: str, strict: bool = False) -> %.*s ! "
             "%.*s.JsonError | %.*s.JsonPathError:\n"
             "    \"\"\"Derived by @derive[json]: `json.decode[%.*s]`.\"\"\"\n"
             "    djv = %.*s.parse(text) !\n"
             "    return " DTPL_PH "%d(djv, strict, \"$\", \"\") !\n\n\n",
             ph_dec, sl, d->text, jl, J, jl, J, sl, d->text, jl, J, ph_in);
    dtpl_put(j,
             "task " DTPL_PH "%d(v: %.*s) -> str:\n"
             "    \"\"\"Derived by @derive[json]: `json.encode`.\"\"\"\n"
             "    mut djw: List[str] = []\n"
             "    " DTPL_PH "%d(djw, v)\n"
             "    return \"\".join(djw)\n\n\n",
             ph_enc, sl, d->text, ph_w);
}

/* ---- the writer ---------------------------------------------------------
 *
 * `json.encode` writes the text as pieces into a `List[str]`, joined once at
 * the end, with no Json tree in between (a str grown by `+` through a struct
 * field copies the whole text per piece): jd_write writes the statements that
 * append the JSON text of expression @p s of type @p t to `djw`. Every key is a
 * field or variant name, an identifier, so it needs no escaping. */
static void
jd_append(dtpl_t *j, int depth, const char *fmt, ...)
{
    if (j->oom) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    char probe[1];
    int n = vsnprintf(probe, sizeof probe, fmt, ap);
    va_end(ap);
    char *piece = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (piece == NULL) {
        j->oom = true;
        return;
    }
    va_start(ap, fmt);
    (void)vsnprintf(piece, (size_t)n + 1, fmt, ap);
    va_end(ap);
    dtpl_indent(j, depth);
    dtpl_put(j, "djw.append(%s)\n", piece);
    free(piece);
}

static void
jd_write(dtpl_t *j, const type_t *t, const velo_ast_node_t *ann, const char *s,
         int depth)
{
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    switch (t->kind) {
    case TY_OPTIONAL: {
        /* bound to a local: only a local's None test narrows */
        int v = j->tmp++;
        char vn[32];
        (void)snprintf(vn, sizeof vn, "dj%d", v);
        dtpl_indent(j, depth);
        dtpl_put(j, "dj%d = %s\n", v, s);
        dtpl_indent(j, depth);
        dtpl_put(j, "if dj%d is not None:\n", v);
        jd_write(j, t->elem, ann->a, vn, depth + 1);
        dtpl_indent(j, depth);
        dtpl_put(j, "else:\n");
        jd_append(j, depth + 1, "\"null\"");
        return;
    }
    case TY_INT:
        jd_append(j, depth, "str(%s)", s);
        return;
    case TY_FLOAT:
        jd_append(j, depth, "%.*s._ej_float_text(%s)", jl, J, s);
        return;
    case TY_BOOL:
        jd_append(j, depth, "%.*s._bool_text(%s)", jl, J, s);
        return;
    case TY_STRING:
        jd_append(j, depth, "\"\\\"\" + %.*s._escape_str(%s) + \"\\\"\"", jl, J,
                  s);
        return;
    case TY_ENUM:
    case TY_STRUCT:
    case TY_SUM: {
        int ph = dtpl_ph(j, jd_w_lex(j->tc, t->sdecl));
        dtpl_indent(j, depth);
        dtpl_put(j, DTPL_PH "%d(djw, %s)\n", ph, s);
        return;
    }
    case TY_LIST:
    case TY_DICT: {
        const bool list = t->kind == TY_LIST;
        int k = j->tmp++;
        int e = j->tmp++;
        char en[32];
        jd_append(j, depth, "%s", list ? "\"[\"" : "\"{\"");
        dtpl_indent(j, depth);
        dtpl_put(j, "mut dj%d: int = 0\n", k);
        dtpl_indent(j, depth);
        dtpl_put(j, "for dj%d in %s:\n", e, s);
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "if dj%d > 0:\n", k);
        jd_append(j, depth + 2, "\",\"");
        if (list) {
            (void)snprintf(en, sizeof en, "dj%d", e);
            jd_write(j, t->elem, ann->items.items[0], en, depth + 1);
        } else {
            jd_append(j, depth + 1,
                      "\"\\\"\" + %.*s._escape_str(dj%d) + \"\\\":\"", jl, J,
                      e);
            dtpl_indent(j, depth + 1);
            dtpl_put(j, "dj%dv = %s[dj%d]\n", e, s, e);
            (void)snprintf(en, sizeof en, "dj%dv", e);
            jd_write(j, t->elem, ann->items.items[1], en, depth + 1);
        }
        dtpl_indent(j, depth + 1);
        dtpl_put(j, "dj%d += 1\n", k);
        jd_append(j, depth, "%s", list ? "\"]\"" : "\"}\"");
        return;
    }
    default:
        j->oom = true; /* unreachable: jd_type_ok vetted every field */
        return;
    }
}

/* The head of writer task @p ph_w for the type being derived. */
static void
jd_write_w_head(dtpl_t *j, int ph_w)
{
    const velo_ast_node_t *d = j->decl;
    dtpl_put(j, "task " DTPL_PH "%d(mut djw: List[str], v: %.*s) -> None:\n",
             ph_w, (int)d->text_len, d->text);
    dtpl_put(j, "    \"\"\"Derived by @derive[json]: append v's JSON "
                "text.\"\"\"\n");
}

/* The fields of struct @p sd, each `,"name":<value>` (no comma before the
 * first unless @p after_tag), read from `<recv>.<field>` or, when @p recv is
 * NULL, from the locals dj<base + i>. */
static void
jd_write_fields(dtpl_t *j, const velo_ast_node_t *sd, const char *recv,
                int base, bool after_tag, int depth)
{
    for (size_t i = 0; i < sd->items.count && !j->oom; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        type_t ft = tc_field_type(j->tc, f);
        jd_append(j, depth, "\"%s\\\"%.*s\\\":\"",
                  i == 0 && !after_tag ? "" : ",", (int)f->text_len, f->text);
        char local[32];
        (void)snprintf(local, sizeof local, "dj%d", base + (int)i);
        char *sn = recv != NULL ? dtpl_field_expr(j, recv, f) : local;
        if (sn == NULL) {
            return;
        }
        jd_write(j, &ft, f->a, sn, depth);
        if (sn != local) {
            free(sn);
        }
    }
}

/* The writer task of a struct: null for None, else the object. */
static void
jd_write_struct_w_task(dtpl_t *j, int ph_w)
{
    jd_write_w_head(j, ph_w);
    dtpl_put(j, "    if v == None:\n");
    jd_append(j, 2, "\"null\"");
    dtpl_put(j, "        return\n");
    jd_append(j, 1, "\"{\"");
    jd_write_fields(j, j->decl, "v", 0, false, 1);
    jd_append(j, 1, "\"}\"");
    dtpl_put(j, "\n\n");
}

/* The writer task of an enum: its member's JSON string. */
static void
jd_write_enum_w_task(dtpl_t *j, int ph_w)
{
    const velo_ast_node_t *ed = j->decl;
    const char *J = j->mq;
    int jl = (int)j->mq_len;
    jd_write_w_head(j, ph_w);
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *m = ed->items.items[i];
        dtpl_put(j, "    if v == %.*s.%.*s:\n", (int)ed->text_len, ed->text,
                 (int)m->text_len, m->text);
        dtpl_indent(j, 2);
        dtpl_put(j, "djw.append(\"\\\"\" + %.*s._escape_str(", jl, J);
        dtpl_member_text(j, m);
        dtpl_put(j, ") + \"\\\"\")\n");
        dtpl_put(j, "        return\n");
    }
    jd_append(j, 1, "\"null\"");
    dtpl_put(j, "\n\n");
}

/* The writer task of a sum: each variant destructured, its object written
 * with the tag first; None is null. */
static void
jd_write_sum_w_task(dtpl_t *j, int ph_w)
{
    const velo_ast_node_t *sum = j->decl;
    jd_write_w_head(j, ph_w);
    dtpl_put(j, "    match v:\n");
    for (size_t i = 0; i < sum->items.count && !j->oom; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(j->tc, sum, v);
        if (vd == NULL) {
            j->oom = true; /* unreachable: synthesize_json_sum resolved it */
            return;
        }
        int base = j->tmp;
        j->tmp += (int)vd->items.count;
        dtpl_put_variant_case(j, v);
        for (size_t k = 0; k < vd->items.count; k++) {
            dtpl_put(j, "%sdj%d", k == 0 ? "" : ", ", base + (int)k);
        }
        dtpl_put(j, "):\n");
        jd_append(j, 3, "\"{\\\"type\\\":\\\"%.*s\\\"\"", (int)v->text_len,
                  v->text);
        jd_write_fields(j, vd, NULL, base, true, 3);
        jd_append(j, 3, "\"}\"");
    }
    dtpl_put(j, "        case _:\n");
    jd_append(j, 3, "\"null\"");
    dtpl_put(j, "\n\n");
}

velo_error_code_t
synthesize_json_struct(tc_t *tc, velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *existing = method_lookup(sdecl, "to_json", 7);
    if (existing != NULL) {
        if (existing->derived) {
            return VELO_SUCCESS; /* a previous check's own injection */
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[json]' on '%.*s': it already declares to_json — "
                "remove one",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    if (velo_ast_decl_is_generic(sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[json]' on generic struct '%.*s' is not supported",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, sdecl, "json", "dj")) {
        return VELO_ERROR_LANG_TYPE;
    }
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        type_t ft = tc_field_type(tc, f);
        const type_t *why = NULL;
        if (!jd_type_ok(&ft, f->a, &why)) {
            const bool named = why->kind == TY_STRUCT || why->kind == TY_ENUM ||
                               why->kind == TY_SUM;
            const char *hint =
                named && !jd_derives(why->sdecl)
                    ? "add @derive[json] to that type"
                    : "int, float, bool, str, List[T], Dict[str, T] or a "
                      "@derive[json] struct, enum or sum type";
            tc_fail(tc, VELO_ERROR_LANG_TYPE, f,
                    "'@derive[json]' on '%.*s': field '%.*s' of type %s has no "
                    "JSON form (%s)",
                    (int)sdecl->text_len, sdecl->text, (int)f->text_len,
                    f->text, tn(*why), hint);
            return VELO_ERROR_LANG_TYPE;
        }
    }
    int ph_in = dtpl_ph(&j, jd_in_lex(tc, sdecl));
    int ph_from = dtpl_ph(&j, jd_from_lex(tc, sdecl));
    int ph_dec = dtpl_ph(&j, jd_decode_lex(tc, sdecl));
    int ph_enc = dtpl_ph(&j, jd_encode_lex(tc, sdecl));
    int ph_w = dtpl_ph(&j, jd_w_lex(tc, sdecl));
    bool minted =
        ph_in >= 0 && ph_from >= 0 && ph_dec >= 0 && ph_enc >= 0 && ph_w >= 0;
    int *ph_def = calloc(sdecl->items.count + 1, sizeof *ph_def);
    if (ph_def == NULL) {
        j.oom = true;
    }
    for (size_t i = 0; ph_def != NULL && i < sdecl->items.count; i++) {
        if (sdecl->items.items[i]->b != NULL) {
            ph_def[i] = dtpl_ph(&j, jd_def_lex(tc, sdecl, i));
            minted = minted && ph_def[i] >= 0;
        }
    }
    dtpl_put(&j, "\"\"\"Derived by @derive[json].\"\"\"\n\n\n");
    if (ph_def != NULL) {
        jd_write_in_task(&j, ph_in, ph_def, sdecl->items.count);
        jd_write_def_tasks(&j, ph_def, sdecl->items.count);
    }
    jd_write_doors(&j, ph_in, ph_from, ph_dec, ph_enc, ph_w);
    jd_write_struct_w_task(&j, ph_w);
    jd_write_to_json(&j);
    free(ph_def);
    return dtpl_finish(&j, minted);
}

velo_error_code_t
synthesize_json_enum(tc_t *tc, velo_ast_node_t *edecl, uint32_t mask)
{
    const velo_ast_node_t *existing = method_lookup(edecl, "to_json", 7);
    if (existing != NULL) {
        if (existing->derived) {
            return VELO_SUCCESS; /* a previous check's own injection */
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, edecl,
                "'@derive[json]' on '%.*s': it already declares to_json — "
                "remove one",
                (int)edecl->text_len, edecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    if ((mask & VELO_LANG_META_ENUM_FLAGS) != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, edecl,
                "'@derive[json]' on '@flags' enum '%.*s' is not supported: a "
                "combination of flags has no member name to write",
                (int)edecl->text_len, edecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, edecl, "json", "dj")) {
        return VELO_ERROR_LANG_TYPE;
    }
    j.str_enum = (mask & VELO_LANG_META_DERIVE_STR) != 0;
    int ph_in = dtpl_ph(&j, jd_in_lex(tc, edecl));
    int ph_from = dtpl_ph(&j, jd_from_lex(tc, edecl));
    int ph_dec = dtpl_ph(&j, jd_decode_lex(tc, edecl));
    int ph_enc = dtpl_ph(&j, jd_encode_lex(tc, edecl));
    int ph_w = dtpl_ph(&j, jd_w_lex(tc, edecl));
    dtpl_put(&j, "\"\"\"Derived by @derive[json].\"\"\"\n\n\n");
    jd_write_enum_in_task(&j, ph_in);
    jd_write_doors(&j, ph_in, ph_from, ph_dec, ph_enc, ph_w);
    jd_write_enum_w_task(&j, ph_w);
    jd_write_enum_to_json(&j);
    return dtpl_finish(&j, ph_in >= 0 && ph_from >= 0 && ph_dec >= 0 &&
                               ph_enc >= 0 && ph_w >= 0);
}

velo_error_code_t
synthesize_json_sum(tc_t *tc, velo_ast_node_t *sumdecl)
{
    const char *out = jd_out_lex(tc, sumdecl);
    if (out != NULL && sig_lookup_any(tc, out, (uint32_t)strlen(out)) != NULL) {
        return VELO_SUCCESS; /* a previous check's own injection */
    }
    dtpl_t j;
    if (!dtpl_begin(tc, &j, sumdecl, "json", "dj")) {
        return VELO_ERROR_LANG_TYPE;
    }
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vd = dtpl_variant_decl(tc, sumdecl, v);
        if (vd == NULL || !jd_derives(vd)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, v->a != NULL ? sumdecl : v,
                    "'@derive[json]' on sum type '%.*s': variant '%.*s' has "
                    "no JSON form (add @derive[json] to it)",
                    (int)sumdecl->text_len, sumdecl->text, (int)v->text_len,
                    v->text);
            return VELO_ERROR_LANG_TYPE;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *u = sumdecl->items.items[k];
            if (u->text_len == v->text_len &&
                memcmp(u->text, v->text, v->text_len) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sumdecl,
                        "'@derive[json]' on sum type '%.*s': two variants "
                        "are spelled '%.*s' and would share one JSON tag",
                        (int)sumdecl->text_len, sumdecl->text, (int)v->text_len,
                        v->text);
                return VELO_ERROR_LANG_TYPE;
            }
        }
    }
    int ph_in = dtpl_ph(&j, jd_in_lex(tc, sumdecl));
    int ph_from = dtpl_ph(&j, jd_from_lex(tc, sumdecl));
    int ph_dec = dtpl_ph(&j, jd_decode_lex(tc, sumdecl));
    int ph_enc = dtpl_ph(&j, jd_encode_lex(tc, sumdecl));
    int ph_out = dtpl_ph(&j, out);
    int ph_w = dtpl_ph(&j, jd_w_lex(tc, sumdecl));
    dtpl_put(&j, "\"\"\"Derived by @derive[json].\"\"\"\n\n\n");
    jd_write_sum_in_task(&j, ph_in);
    jd_write_sum_out_task(&j, ph_out);
    jd_write_doors(&j, ph_in, ph_from, ph_dec, ph_enc, ph_w);
    jd_write_sum_w_task(&j, ph_w);
    return dtpl_finish(&j, ph_in >= 0 && ph_from >= 0 && ph_dec >= 0 &&
                               ph_enc >= 0 && ph_out >= 0 && ph_w >= 0);
}

/* ---- the call sites ------------------------------------------------------ */

const velo_ast_node_t *
json_from_target(tc_t *tc, const velo_ast_node_t *callee)
{
    if (callee->kind != VELO_AST_ATTR || callee->text_len != 9 ||
        memcmp(callee->text, "from_json", 9) != 0) {
        return NULL;
    }
    const velo_ast_node_t *sd = dtpl_named_type(tc, callee->a);
    if (sd == NULL || (sd->kind != VELO_AST_SUM_DECL &&
                       method_lookup(sd, "from_json", 9) != NULL)) {
        return NULL;
    }
    return sd;
}

type_t
check_json_from_call(tc_t *tc, const velo_ast_node_t *node,
                     velo_ast_node_t *callee, const velo_ast_node_t *sd)
{
    return dtpl_call_minted(tc, node, callee, sd, jd_from_lex(tc, sd),
                            "'from_json'", "json", VELO_LANG_META_DERIVE_JSON);
}

/* `json.decode[T](…)`: the callee is an INDEX over the ATTR `decode` of the
 * json module (by its qualifier here), not shadowed by a local. */
const velo_ast_node_t *
json_decode_target(tc_t *tc, const velo_ast_node_t *callee)
{
    return dtpl_index_door(tc, callee, "json", "decode", 6);
}

type_t
check_json_decode_call(tc_t *tc, const velo_ast_node_t *node,
                       velo_ast_node_t *callee, const velo_ast_node_t *tyexpr)
{
    const velo_ast_node_t *sd = dtpl_named_type(tc, tyexpr);
    if (sd == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, tyexpr,
                "'json.decode[T]' needs a @derive[json] type for T");
        return scalar(TY_ANY);
    }
    return dtpl_call_minted(tc, node, callee, sd, jd_decode_lex(tc, sd),
                            "'json.decode[T]'", "json",
                            VELO_LANG_META_DERIVE_JSON);
}

bool
json_encode_target(tc_t *tc, const velo_ast_node_t *callee)
{
    if (callee->kind == VELO_AST_INDEX) {
        return callee->b != NULL && callee->items.count == 0 &&
               dtpl_is_module_member(tc, callee->a, "json", "encode", 6);
    }
    return dtpl_is_module_member(tc, callee, "json", "encode", 6);
}

/* `json.encode(v)` / `json.encode[T](v)`: v must be a value of a
 * `@derive[json]` type (T's, when named), checked here so the error names
 * the call; the callee is then rewritten into that type's minted encoder. */
type_t
check_json_encode_call(tc_t *tc, const velo_ast_node_t *node,
                       velo_ast_node_t *callee)
{
    const velo_ast_node_t *named = NULL;
    if (callee->kind == VELO_AST_INDEX) {
        named = dtpl_named_type(tc, callee->b);
        if (named == NULL || !jd_derives(named)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee->b,
                    "'json.encode[T]' needs a @derive[json] type for T");
            return scalar(TY_ANY);
        }
    }
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'json.encode' takes exactly one argument, got %zu",
                node->items.count);
        return scalar(TY_ANY);
    }
    /* Checked again by check_task_sig_call after the rewrite, as `.of`'s
     * argument is: checking an expression twice must stay idempotent. */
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
    if ((at.kind != TY_STRUCT && at.kind != TY_ENUM && at.kind != TY_SUM) ||
        !jd_derives(at.sdecl) || (named != NULL && target != named)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "'json.encode' needs a value of a @derive[json] type%s%.*s, "
                "got %s",
                named != NULL ? " " : "",
                named != NULL ? (int)named->text_len : 0,
                named != NULL ? named->text : "", tn(at));
        return scalar(TY_ANY);
    }
    return dtpl_call_minted(tc, node, callee, target, jd_encode_lex(tc, target),
                            "'json.encode'", "json",
                            VELO_LANG_META_DERIVE_JSON);
}

bool
json_sum_to_json_target(const velo_ast_node_t *callee, type_t recv)
{
    return callee->kind == VELO_AST_ATTR && callee->text_len == 7 &&
           memcmp(callee->text, "to_json", 7) == 0 && recv.kind == TY_SUM &&
           jd_derives(recv.sdecl);
}

/* `x.to_json()` on a sum: the call becomes `<S>___I___jsonout<mod>(x)`, the
 * receiver its one argument. */
type_t
check_json_sum_to_json_call(tc_t *tc, const velo_ast_node_t *node,
                            velo_ast_node_t *callee, type_t recv)
{
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'to_json' takes no arguments, got %zu", node->items.count);
        return scalar(TY_ANY);
    }
    const char *minted = jd_out_lex(tc, recv.sdecl);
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
