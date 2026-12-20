/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* --facts: what the compiler knows about one task or method. Each fact is
 * read from the report of the one pass that decides it (the shared plans, the
 * placement classification, the rewind predicate, the C gates): a row of that
 * report, selected by declaration. This file holds no rule. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen.h"
#include "velo/lang/escape.h"
#include "velo/lang/exit_plan.h"
#include "velo/lang/mangle.h" /* a minted name's joint */
#include "velo/lang/placement.h"
#include "velo/lang/query.h"
#include "velo/lang/reach.h"
#include "velo/lang/token.h"
#include "velo/lang/touches.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/uses.h"
#include "velo/lang/value.h"

#include "query_internal.h"

/* Everything @p f received since it opened, then closed. */
static bool
drain(FILE *f, q_str_t *out)
{
    bool ok = fseek(f, 0, SEEK_SET) == 0 && q_str_read(out, f);
    fclose(f);
    return ok;
}

typedef size_t (*q_trace_fn)(const velo_ast_node_t *, uint16_t, FILE *);

/* The rows @p trace prints of module @p mod_id's declarations. */
static bool
capture_trace(q_trace_fn trace, const velo_ast_node_t *program, uint16_t mod_id,
              q_str_t *out)
{
    FILE *f = tmpfile();
    if (f == NULL) {
        return false;
    }
    (void)trace(program, mod_id, f);
    return drain(f, out);
}

static bool
capture_captures(const velo_ast_node_t *program, uint16_t mod_id, q_str_t *out)
{
    velo_lang_capture_plan_t *plan = NULL;
    const velo_ast_node_t *bad = NULL;
    if (velo_lang_capture_plan_create(program, &plan, &bad) != VELO_SUCCESS) {
        return false;
    }
    FILE *f = tmpfile();
    if (f == NULL) {
        velo_lang_capture_plan_destroy(plan);
        return false;
    }
    (void)velo_lang_capture_plan_print(plan, mod_id, f);
    velo_lang_capture_plan_destroy(plan);
    return drain(f, out);
}

/* Does the row tail @p tail (@p tn bytes) end in verdict @p v (@p vn bytes),
 * which may be followed by a parenthesised note (`: eligible (mints nothing:
 * no scope)` is the verdict `: eligible` with a note)? Only `escapes` asks
 * this way: its noted verdict means no rewind, `rewinds` keeps the exact one.
 */
static bool
verdict_is(const char *tail, size_t tn, const char *v, size_t vn)
{
    if (tn >= vn && memcmp(tail + tn - vn, v, vn) == 0) {
        return true;
    }
    if (tn == 0 || tail[tn - 1] != ')') {
        return false;
    }
    for (size_t i = 0; i + vn + 2 <= tn; i++) {
        if (memcmp(tail + i, v, vn) == 0 && tail[i + vn] == ' ' &&
            tail[i + vn + 1] == '(') {
            return true;
        }
    }
    return false;
}

/* The rows of @p report for declaration @p qual: `<kind>: <qual>@<tail>`. Each
 * tail, cut at @p stop when it holds it, goes to @p out `; `-separated.
 * @p suffix, when non-NULL, keeps only the rows ending in it (dropped from
 * the tail) and @p reject drops those ending in it. @return the row count. */
static size_t
rows_of(const char *report, const char *kind, const char *qual,
        const char *stop, const char *suffix, const char *reject, q_str_t *out)
{
    size_t count = 0;
    size_t kn = strlen(kind);
    size_t qn = strlen(qual);
    for (const char *p = report; *p != '\0';) {
        const char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        const char *tail = p + kn + 2 + qn + 1;
        bool hit = n > kn + 2 + qn + 1 && memcmp(p, kind, kn) == 0 &&
                   memcmp(p + kn, ": ", 2) == 0 &&
                   memcmp(p + kn + 2, qual, qn) == 0 && p[kn + 2 + qn] == '@';
        if (hit) {
            size_t tn = (size_t)(p + n - tail);
            size_t sn = suffix != NULL ? strlen(suffix) : 0;
            size_t rn = reject != NULL ? strlen(reject) : 0;
            hit = (suffix == NULL ||
                   (tn >= sn && memcmp(tail + tn - sn, suffix, sn) == 0)) &&
                  (reject == NULL || !verdict_is(tail, tn, reject, rn));
            if (hit) {
                tn -= sn;
                if (stop != NULL) {
                    for (size_t i = 0; i + strlen(stop) <= tn; i++) {
                        if (memcmp(tail + i, stop, strlen(stop)) == 0) {
                            tn = i;
                            break;
                        }
                    }
                }
                if (count != 0) {
                    q_str_puts(out, "; ");
                }
                q_str_put(out, tail, tn);
                count++;
            }
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    return count;
}

/* One answered fact. */
typedef struct {
    const char *fact;
    q_str_t value;
} q_fact_t;

enum {
    Q_PARKS,
    Q_FAILS,
    Q_EXITS,
    Q_MUTATES,
    Q_CAPTURES,
    Q_PLACEMENT,
    Q_ESCAPES,
    Q_REWRITES,
    Q_REWINDS,
    Q_NATIVE,
    Q_USES,
    Q_TOUCHES,
    Q_NFACTS
};

static const char *const g_fact_names[Q_NFACTS] = {
    "parks",   "fails",    "exits",   "mutates", "captures", "placement",
    "escapes", "rewrites", "rewinds", "native",  "uses",     "touches",
};

static void
put_or_none(q_str_t *v)
{
    if (v->n == 0) {
        q_str_puts(v, "none");
    }
}

/* The reports of the whole module: one read of each, per instance rows. */
typedef struct {
    q_str_t cancel;
    q_str_t exits;
    q_str_t captures;
    q_str_t spawns;
    q_str_t scopes;
    q_str_t declines;
    bool has_main;
    bool library;     /* the program has no main: it may be imported */
    const char *from; /* the importer judged in (`--from`), or NULL */
    bool native_ok;
    q_str_t native_error;
} q_reports_t;

static void
reports_free(q_reports_t *r)
{
    q_str_free(&r->cancel);
    q_str_free(&r->exits);
    q_str_free(&r->captures);
    q_str_free(&r->spawns);
    q_str_free(&r->scopes);
    q_str_free(&r->declines);
    q_str_free(&r->native_error);
}

static void
fact_fails(const velo_ast_node_t *d, q_str_t *v)
{
    const struct velo_lang_type *t = d->a != NULL ? d->a->rtype : d->rtype;
    const velo_ast_node_t *e =
        t != NULL && t->kind == VELO_LT_ERRUNION ? t->sdecl : NULL;
    if (e != NULL && e->kind == VELO_AST_SUM_DECL &&
        e->op == VELO_TOK_KW_ERROR) {
        /* Several errors: the variants of the sum the checker synthesized. */
        for (size_t i = 0; i < e->items.count; i++) {
            q_str_puts(v, i > 0 ? " | " : "");
            q_str_put(v, e->items.items[i]->text, e->items.items[i]->text_len);
        }
    } else if (e != NULL) {
        q_str_put(v, e->text, e->text_len);
    } else {
        q_str_puts(v, "none");
    }
}

static void
fact_mutates(const velo_ast_node_t *d, q_str_t *v)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p->kind == VELO_AST_PARAM && p->flag) {
            if (v->n != 0) {
                q_str_puts(v, ", ");
            }
            q_str_put(v, p->text, p->text_len);
        }
    }
    put_or_none(v);
}

/* The front end's rewrites of @p d's body: the self tail calls the checker
 * turned into a `continue` of the loop it wrapped around the body
 * (typecheck_tailcall.c), each at the call's position. */
typedef struct {
    const velo_ast_node_t *loop;
    q_str_t at;
    size_t n;
} q_rewrites_t;

static velo_ast_visit_t
tail_site_visit(const velo_ast_node_t *n, void *ctx)
{
    q_rewrites_t *q = ctx;
    if (velo_ast_is_tail_call_site(q->loop, n)) {
        char at[32];
        snprintf(at, sizeof at, "%s%u:%u", q->n != 0 ? ", " : "", n->line,
                 n->col);
        q_str_puts(&q->at, at);
        q->n++;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The sliced parameter of slice worker @p w: its offset is the last
 * parameter, `<param>___I___off`, so the name up to the joint. */
static void
put_sliced_param(const velo_ast_node_t *w, q_str_t *v)
{
    const velo_ast_node_t *off = w->items.items[w->items.count - 1];
    size_t n = off->text_len;
    for (size_t i = 0; i + VELO_MANGLE_JOINT_INTERNAL_LEN <= off->text_len;
         i++) {
        if (memcmp(off->text + i, VELO_MANGLE_JOINT_INTERNAL,
                   VELO_MANGLE_JOINT_INTERNAL_LEN) == 0) {
            n = i;
            break;
        }
    }
    q_str_put(v, off->text, n);
}

static void
fact_rewrites(const velo_ast_node_t *d, q_str_t *v)
{
    for (const velo_ast_node_t *w = velo_ast_body_worker(d); w != NULL;
         w = velo_ast_body_worker(w)) {
        q_str_puts(v, v->n != 0 ? "; " : "");
        if (w->body_rewrite == VELO_AST_BODY_ACCUMULATOR) {
            q_str_puts(v, "the str built after the self call is carried as "
                          "a prefix");
        } else if (w->body_rewrite == VELO_AST_BODY_SLICE_OFFSET) {
            q_str_puts(v, "recursion over a slice of ");
            put_sliced_param(w, v);
            q_str_puts(v, " reads it by offset");
        }
    }
    q_rewrites_t q = {.loop = velo_ast_tail_loop(velo_ast_running_body(d))};
    if (q.loop != NULL) {
        (void)velo_ast_visit(q.loop->b, tail_site_visit, &q);
        q_str_puts(v, v->n != 0 ? "; " : "");
        q_str_puts(v, q.n == 1 ? "self tail call at " : "self tail calls at ");
        q_str_puts(v, q_str_c(&q.at));
        q_str_puts(v, " run as a loop");
        q_str_free(&q.at);
    }
    put_or_none(v);
}

bool
q_record_str(const char *rec, size_t n, const char *key, q_str_t *out)
{
    char pat[32];
    int pn = snprintf(pat, sizeof pat, "\"%s\":\"", key);
    for (size_t i = 0; i + (size_t)pn <= n; i++) {
        if (memcmp(rec + i, pat, (size_t)pn) != 0) {
            continue;
        }
        for (const char *c = rec + i + pn; c < rec + n && *c != '"'; c++) {
            if (*c == '\\' && c + 1 < rec + n) {
                c++;
            }
            q_str_put(out, c, 1);
        }
        return true;
    }
    return false;
}

uint32_t
q_record_num(const char *rec, size_t n, const char *pat)
{
    const size_t pn = strlen(pat);
    for (size_t i = 0; i + pn < n; i++) {
        if (memcmp(rec + i, pat, pn) == 0) {
            return (uint32_t)strtoul(rec + i + pn, NULL, 10);
        }
    }
    return 0;
}

/* Does the decline record @p rec (@p n bytes) belong to @p decl, a declaration
 * of this module spanning lines @p first to @p last? A record names a method
 * bare, so its line tells two `go`s apart; its name is a clone's source name.
 * A generated method's records sit in the macro's quote, outside @p first to
 * @p last, so its own line decides: two structs generated from ONE macro share
 * that line and a body. A record with no line is matched by name. */
static bool
record_is_decl(const char *rec, size_t n, const velo_ast_node_t *decl,
               uint32_t first, uint32_t last, bool generated)
{
    const char *want = decl->src_name != NULL ? decl->src_name : decl->text;
    const size_t wn =
        decl->src_name != NULL ? decl->src_name_len : decl->text_len;
    const uint32_t line = q_record_num(rec, n, "\"line\":");
    q_str_t name = {0};
    bool hit =
        q_record_str(rec, n, "decl", &name) && name.n == wn &&
        memcmp(q_str_c(&name), want, wn) == 0 &&
        q_record_num(rec, n, "\"mod\":") == decl->mod_id &&
        (line == 0 ||
         (generated ? q_record_num(rec, n, "\"decl_line\":") == decl->line
                    : line >= first && line <= last));
    q_str_free(&name);
    return hit;
}

q_native_t
q_native_of(const char *records, bool lowered, const velo_ast_node_t *decl,
            uint32_t first, uint32_t last, bool generated, q_str_t *rows)
{
    if (lowered) {
        return Q_NATIVE_LOWERED;
    }
    size_t count = 0;
    for (const char *p = records; *p != '\0';) {
        const char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        q_str_t msg = {0};
        q_str_t rule = {0};
        if (record_is_decl(p, n, decl, first, last, generated) &&
            q_record_str(p, n, "message", &msg) &&
            q_record_str(p, n, "rule", &rule)) {
            const char *rt = q_str_c(&rule);
            const char *colon = memchr(rt, ':', rule.n);
            q_str_puts(rows, count == 0 ? "" : "; ");
            q_str_put(rows, q_str_c(&msg), msg.n);
            q_str_puts(rows, " (");
            q_str_put(rows, rt, colon != NULL ? (size_t)(colon - rt) : rule.n);
            q_str_puts(rows, ")");
            count++;
        }
        q_str_free(&msg);
        q_str_free(&rule);
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    return count == 0 ? Q_NATIVE_UNDECIDED : Q_NATIVE_DECLINED;
}

/* The program the facts were judged in: this module's own, or the
 * importer's that `--from` named. */
static void
put_judged(const q_reports_t *r, q_str_t *v)
{
    if (r->from != NULL) {
        q_str_puts(v, r->from);
    } else {
        q_str_puts(v, "this module");
    }
}

/* The C backend's verdict, from the --why-not-native records of @p decl. */
static void
fact_native(const q_reports_t *r, const velo_ast_node_t *decl, uint32_t first,
            uint32_t last, bool generated, q_str_t *v)
{
    if (!r->has_main) {
        q_str_puts(v, "not asked: the C backend compiles whole programs and ");
        put_judged(r, v);
        q_str_puts(v, " has no main");
        return;
    }
    q_str_t rows = {0};
    switch (q_native_of(q_str_c(&r->declines), r->native_ok, decl, first, last,
                        generated, &rows)) {
    case Q_NATIVE_LOWERED:
        q_str_puts(v, "yes");
        break;
    case Q_NATIVE_DECLINED:
        q_str_puts(v, "declined: ");
        q_str_put(v, q_str_c(&rows), rows.n);
        break;
    case Q_NATIVE_UNDECIDED:
        q_str_puts(v, "not decided: the program declined elsewhere: ");
        q_str_puts(v, q_str_c(&r->native_error));
        break;
    }
    q_str_free(&rows);
}

/* A scope verdict of a program with no main is judged without its importers:
 * a task another module calls is no region root in the importing program, so
 * the merged program can refuse what a rewinds row claims and accept what an
 * escapes row refuses. Prefixes a non-empty @p v with that caveat. */
static void
label_module_alone(const q_reports_t *r, q_str_t *v, const char *flip)
{
    if (!r->library || v->n == 0) {
        return;
    }
    q_str_t rows = *v;
    memset(v, 0, sizeof *v);
    q_str_puts(v, "(");
    put_judged(r, v);
    q_str_puts(v, " alone; an importer may ");
    q_str_puts(v, flip);
    q_str_puts(v, " it) ");
    q_str_puts(v, q_str_c(&rows));
    q_str_free(&rows);
}

/* The capability classes @p d can reach (uses.h), and where the walk stopped
 * following when it could not. In a module with no main the walk sees only
 * this module's satisfiers and task values, so the answer says so (an
 * importer may hand the task more). */
static void
fact_uses(velo_lang_reach_t *reach, const velo_ast_node_t *d,
          const q_reports_t *r, q_str_t *v)
{
    velo_lang_uses_t u;
    if (!velo_lang_uses_of(reach, d, &u)) {
        q_str_puts(v, "unavailable: out of memory");
        return;
    }
    char names[96];
    velo_lang_uses_names(u.classes, names, sizeof names);
    if (r->library) {
        q_str_puts(v, "(");
        put_judged(r, v);
        q_str_puts(v, " alone; an importer may widen it) ");
    }
    q_str_puts(v, names);
    if (u.incomplete) {
        char at[64];
        if (u.unknown != NULL) {
            snprintf(at, sizeof at, " (a lower bound: the call at %u:%u)",
                     u.unknown->line, u.unknown->col);
        } else {
            snprintf(at, sizeof at, " (a lower bound)");
        }
        q_str_puts(v, at);
    }
}

/* The `touches` effect of @p d (velo/lang/touches.h), each member at the
 * first site of @p d's own code that adds it. A module with no main is
 * labelled as `uses` is: an importer may hand the task more satisfiers. */
static void
fact_touches(velo_lang_touches_ctx_t *tc, const velo_ast_node_t *d,
             const q_reports_t *r, q_str_t *v)
{
    velo_lang_touches_t t;
    if (tc == NULL || !velo_lang_touches_of(tc, d, &t)) {
        q_str_puts(v, "unavailable: out of memory");
        return;
    }
    char text[512];
    velo_lang_touches_format(&t, text, sizeof text);
    if (r->library) {
        q_str_puts(v, "(");
        put_judged(r, v);
        q_str_puts(v, " alone; an importer may widen it) ");
    }
    q_str_puts(v, text);
}

/* The facts of one instance, while the check is alive. */
static void
facts_of(const q_decl_t *d, const q_reports_t *r, velo_lang_reach_t *reach,
         velo_lang_touches_ctx_t *tc, q_fact_t *f)
{
    q_str_t qual = {0};
    q_str_t squal = {0};
    if (d->owner != NULL) {
        q_str_put(&qual, d->owner->text, d->owner->text_len);
        q_str_put(&qual, ".", 1);
        q_str_put(&squal, d->owner->text, d->owner->text_len);
        q_str_put(&squal, ".", 1);
    }
    /* A rewritten task's body runs in its worker: the body's facts are the
     * worker's rows, except in the user-facing --why-pinned and
     * --why-not-rewind reports, which key a worker by its source task. */
    const velo_ast_node_t *body = velo_ast_running_body(d->decl);
    q_str_put(&qual, body->text, body->text_len);
    q_str_put(&squal, d->decl->text, d->decl->text_len);
    const char *q = q_str_c(&qual);
    const char *sq = q_str_c(&squal);
    for (int i = 0; i < Q_NFACTS; i++) {
        f[i].fact = g_fact_names[i];
    }

    q_str_t rows = {0};
    size_t parks =
        rows_of(q_str_c(&r->cancel), "park", q, " [", NULL, NULL, &rows);
    char count[32];
    snprintf(count, sizeof count, "%zu", parks);
    q_str_puts(&f[Q_PARKS].value, count);
    if (parks != 0) {
        q_str_puts(&f[Q_PARKS].value, ": ");
        q_str_puts(&f[Q_PARKS].value, q_str_c(&rows));
    }
    q_str_free(&rows);

    fact_fails(d->decl, &f[Q_FAILS].value);
    (void)rows_of(q_str_c(&r->exits), "exit", q, ": ", NULL, NULL,
                  &f[Q_EXITS].value);
    put_or_none(&f[Q_EXITS].value);
    fact_mutates(d->decl, &f[Q_MUTATES].value);
    (void)rows_of(q_str_c(&r->captures), "lambda", q, NULL, NULL, NULL,
                  &f[Q_CAPTURES].value);
    put_or_none(&f[Q_CAPTURES].value);
    (void)rows_of(q_str_c(&r->spawns), "spawn", sq, NULL, NULL, NULL,
                  &f[Q_PLACEMENT].value);
    put_or_none(&f[Q_PLACEMENT].value);
    (void)rows_of(q_str_c(&r->scopes), "scope", sq, NULL, NULL, ": eligible",
                  &f[Q_ESCAPES].value);
    label_module_alone(r, &f[Q_ESCAPES].value, "accept");
    put_or_none(&f[Q_ESCAPES].value);
    fact_rewrites(d->decl, &f[Q_REWRITES].value);
    (void)rows_of(q_str_c(&r->scopes), "scope", sq, NULL, ": eligible", NULL,
                  &f[Q_REWINDS].value);
    label_module_alone(r, &f[Q_REWINDS].value, "refuse");
    put_or_none(&f[Q_REWINDS].value);
    fact_uses(reach, d->decl, r, &f[Q_USES].value);
    fact_touches(tc, d->decl, r, &f[Q_TOUCHES].value);
    q_str_free(&squal);
    q_str_free(&qual);
}

/* Runs the C backend over the program for its gates' verdict; the C goes
 * nowhere. Last: velo_lang_codegen_c ends the recorded types' lifetime. */
static bool
native_verdict(q_session_t *s, q_reports_t *r)
{
    FILE *c = tmpfile();
    FILE *report = tmpfile();
    if (c == NULL || report == NULL) {
        if (c != NULL) {
            fclose(c);
        }
        if (report != NULL) {
            fclose(report);
        }
        return false;
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_codegen_decline_report_set_stream(report, s->module);
    velo_lang_codegen_decline_report_mods(true);
    r->native_ok =
        velo_lang_codegen_c(s->loaded.merged, c, &diag) == VELO_SUCCESS;
    velo_lang_codegen_decline_report_close();
    fclose(c);
    q_str_puts(&r->native_error, diag.msg);
    return drain(report, &r->declines);
}

/* An instance's name: its clone's source spelling, `Box[int].get`. */
static void
instance_name(const q_decl_t *d, q_str_t *out)
{
    const velo_ast_node_t *o = d->owner;
    if (o != NULL) {
        q_str_put(out, o->src_name != NULL ? o->src_name : o->text,
                  o->src_name != NULL ? o->src_name_len : o->text_len);
        q_str_put(out, ".", 1);
        q_str_put(out, d->decl->text, d->decl->text_len);
    } else {
        q_str_put(out,
                  d->decl->src_name != NULL ? d->decl->src_name : d->decl->text,
                  d->decl->src_name != NULL ? d->decl->src_name_len
                                            : d->decl->text_len);
    }
}

static void
print_instance(const q_decl_t *d, bool many, const q_fact_t *f, bool json,
               FILE *out)
{
    q_str_t label = {0};
    instance_name(d, &label);
    if (json) {
        fputs("{\"instance\":", out);
        q_json_str(out, q_str_c(&label), label.n);
        fputs(",\"facts\":{", out);
        for (int i = 0; i < Q_NFACTS; i++) {
            fputs(i != 0 ? "," : "", out);
            q_json_str(out, f[i].fact, strlen(f[i].fact));
            fputc(':', out);
            if (f[i].value.p != NULL) {
                q_json_str(out, f[i].value.p, f[i].value.n);
            } else {
                fputs("\"\"", out);
            }
        }
        fputs("}}", out);
        q_str_free(&label);
        return;
    }
    if (many) {
        fprintf(out, "instance %s\n", q_str_c(&label));
    }
    for (int i = 0; i < Q_NFACTS; i++) {
        fprintf(out, "%s: %s\n", f[i].fact,
                f[i].value.p != NULL ? f[i].value.p : "");
    }
    q_str_free(&label);
}

int
q_print_facts(q_session_t *s, const q_item_t *item, bool json, FILE *out,
              FILE *err)
{
    if (strcmp(item->kind, "task") != 0 && strcmp(item->kind, "method") != 0 &&
        !item->unparsed) {
        fprintf(err,
                "velo: --facts: '%.*s' is a %s; facts are per task or "
                "method\n",
                (int)item->name_len, item->name, item->kind);
        return VELO_QUERY_EXIT_REFUSED;
    }
    if (s->broken) {
        /* Every fact is a verdict on checked code. */
        if (json) {
            fputc('{', out);
            q_json_header(s, out);
            fputs("\"name\":", out);
            q_json_str(out, item->name, item->name_len);
            fputs(",\"instances\":[]}\n", out);
        } else {
            q_text_header(s, out);
            fprintf(out, "facts: unavailable: the %s has errors\n",
                    s->from_module != NULL ? "program" : "module");
        }
        return VELO_QUERY_EXIT_BROKEN;
    }

    q_reports_t r = {0};
    const velo_ast_node_t *program = s->loaded.merged;
    const uint16_t mod = s->mod_id;
    bool ok =
        capture_trace(velo_lang_cancel_plan_trace, program, mod, &r.cancel) &&
        capture_trace(velo_lang_exit_plan_trace, program, mod, &r.exits) &&
        capture_trace(velo_lang_placement_trace, program, mod, &r.spawns) &&
        capture_trace(velo_lang_scope_trace, program, mod, &r.scopes) &&
        capture_captures(program, mod, &r.captures);
    q_decl_t found[Q_MAX_INSTANCES];
    size_t nfound = ok ? q_find_checked(s, item, found, Q_MAX_INSTANCES) : 0;
    q_fact_t(*facts)[Q_NFACTS] = calloc(nfound + 1, sizeof(*facts));
    if (!ok || facts == NULL) {
        free(facts);
        reports_free(&r);
        fputs("velo: --facts: cannot read the compiler's reports\n", err);
        return VELO_QUERY_EXIT_REFUSED;
    }
    const bool has_main = q_entry_has_main(program);
    r.library = !has_main;
    r.from = s->from_module;
    velo_lang_reach_t *reach = velo_lang_reach_create(program);
    velo_lang_touches_ctx_t *tc = velo_lang_touches_create(program);
    for (size_t i = 0; i < nfound; i++) {
        facts_of(&found[i], &r, reach, tc, facts[i]);
    }
    velo_lang_touches_destroy(tc);
    velo_lang_reach_destroy(reach);
    r.has_main = has_main;
    if (r.has_main && !native_verdict(s, &r)) {
        r.has_main = false;
    }
    const uint32_t last =
        q_decl_end_line(&s->toks, q_decl_token(&s->toks, item->line));
    for (size_t i = 0; i < nfound; i++) {
        fact_native(&r, found[i].decl, item->line, last, item->generated,
                    &facts[i][Q_NATIVE].value);
    }

    if (json) {
        fputc('{', out);
        q_json_header(s, out);
        fputs("\"name\":", out);
        q_json_str(out, item->name, item->name_len);
        fprintf(out, ",\"line\":%u,\"instances\":[", item->line);
    } else {
        q_text_header(s, out);
        fprintf(out, "%s %.*s  # %u\n", item->kind, (int)item->name_len,
                item->name, item->line);
        if (nfound == 0 && s->from_module != NULL) {
            fprintf(out,
                    "instances: 0: a generic the program of %s never "
                    "instantiates\n",
                    s->from_module);
        } else if (nfound == 0) {
            fputs("instances: 0: a generic this module never instantiates\n",
                  out);
        }
    }
    for (size_t i = 0; i < nfound; i++) {
        if (json && i != 0) {
            fputc(',', out);
        }
        print_instance(&found[i], nfound > 1, facts[i], json, out);
        for (int k = 0; k < Q_NFACTS; k++) {
            q_str_free(&facts[i][k].value);
        }
    }
    if (json) {
        fputs("]}\n", out);
    }
    free(facts);
    reports_free(&r);
    return VELO_QUERY_EXIT_OK;
}
