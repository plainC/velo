/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* `@facts[...]` contracts (velo/lang/facts.h): each named fact read from the
 * pass that decides it, as `--facts` reads it, and compared. This file holds
 * no rule about a fact, only the comparison. */

#include "velo/lang/facts.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/cancel_plan.h"
#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/escape.h"
#include "velo/lang/meta.h"
#include "velo/lang/reach.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/uses.h"
#include "velo/lang/value.h"
#include "velo/types.h"

#include "query_internal.h" /* the decline record's fields */

/* One task or method that carries a contract. */
typedef struct {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner; /* its struct or enum, or NULL */
    velo_lang_facts_contract_t c;
} fc_item_t;

typedef struct {
    fc_item_t *items;
    size_t n;
    size_t cap;
    bool oom;
} fc_list_t;

static void
fc_push(fc_list_t *l, const velo_ast_node_t *decl, const velo_ast_node_t *owner)
{
    velo_lang_facts_contract_t c;
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b == NULL ||
        velo_ast_decl_is_generic(decl) ||
        velo_lang_meta_facts(decl, &c, NULL) != VELO_SUCCESS || c.at == NULL) {
        return; /* the checker refused a malformed one */
    }
    if (l->n == l->cap) {
        size_t ncap = l->cap == 0 ? 8 : l->cap * 2;
        fc_item_t *grown = realloc(l->items, ncap * sizeof *grown);
        if (grown == NULL) {
            l->oom = true;
            return;
        }
        l->items = grown;
        l->cap = ncap;
    }
    l->items[l->n++] = (fc_item_t){.decl = decl, .owner = owner, .c = c};
}

/* Every main-module task and method with a contract; a generic's clones, not
 * its template. */
static void
fc_collect(const velo_ast_node_t *program, fc_list_t *l)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d == NULL || d->mod_id != 0) {
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL) {
            fc_push(l, d, NULL);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL && !velo_ast_decl_is_generic(d)) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                fc_push(l, d->b->items.items[m], d);
            }
        }
    }
}

/* `Owner.name` or `name`, as the source spells it. */
static void
fc_name(const fc_item_t *it, char *buf, size_t cap)
{
    const velo_ast_node_t *d = it->decl;
    const velo_ast_node_t *o = it->owner;
    const char *dn = d->src_name != NULL ? d->src_name : d->text;
    int dl = (int)(d->src_name != NULL ? d->src_name_len : d->text_len);
    if (o != NULL) {
        const char *on = o->src_name != NULL ? o->src_name : o->text;
        int ol = (int)(o->src_name != NULL ? o->src_name_len : o->text_len);
        (void)snprintf(buf, cap, "%.*s.%.*s", ol, on, dl, dn);
    } else {
        (void)snprintf(buf, cap, "%.*s", dl, dn);
    }
}

/* Where a broken contract goes: @p on_fail when set, else an error in
 * @p list. */
typedef struct {
    velo_lang_diag_list_t *list;
    velo_lang_facts_fail_fn on_fail;
    void *ctx;
} fc_sink_t;

static void
fc_fail(fc_sink_t *diags, const fc_item_t *it, size_t *failed, const char *fact,
        const char *why)
{
    char name[160];
    fc_name(it, name, sizeof name);
    (*failed)++;
    if (diags->on_fail != NULL) {
        diags->on_fail(diags->ctx, name, fact, why, it->c.at->line);
        return;
    }
    (void)velo_lang_diag_add(
        diags->list, VELO_LANG_SEVERITY_ERROR, VELO_ERROR_LANG_TYPE,
        it->c.at->line, it->c.at->col, "@facts[%s] does not hold for '%s': %s",
        fact, name, why);
}

/* `parks=N`: the cancel plan's park points of the body that runs. */
static bool
fc_parks(const velo_ast_node_t *program, const fc_item_t *it, fc_sink_t *diags,
         size_t *failed)
{
    velo_lang_cancel_plan_t *plan = NULL;
    if (velo_lang_cancel_plan_create(program, velo_ast_running_body(it->decl),
                                     &plan) != VELO_SUCCESS) {
        return false;
    }
    if ((int64_t)plan->n_parks != it->c.parks) {
        char why[256];
        int n = snprintf(why, sizeof why, "it parks %zu time%s", plan->n_parks,
                         plan->n_parks == 1 ? "" : "s");
        for (size_t i = 0;
             i < plan->n_parks && i < 3 && n > 0 && (size_t)n < sizeof why;
             i++) {
            const velo_lang_cancel_park_t *p = &plan->parks[i];
            n += snprintf(why + n, sizeof why - (size_t)n, "%s%u:%u %s",
                          i == 0 ? ": " : "; ", p->node->line, p->node->col,
                          velo_lang_cancel_park_kind_id(p->kind));
        }
        if (plan->n_parks > 3 && n > 0 && (size_t)n < sizeof why) {
            (void)snprintf(why + n, sizeof why - (size_t)n, "; ...");
        }
        char fact[48];
        (void)snprintf(fact, sizeof fact, "parks=%lld", (long long)it->c.parks);
        fc_fail(diags, it, failed, fact, why);
    }
    velo_lang_cancel_plan_destroy(plan);
    return true;
}

/* `rewinds=`: does every loop scope of the body that runs get its rewind? */
static void
fc_rewinds(const velo_ast_node_t *program, const fc_item_t *it,
           fc_sink_t *diags, size_t *failed)
{
    velo_lang_escape_why_t why;
    const velo_ast_node_t *loop = velo_lang_scope_first_refusal(
        program, velo_ast_running_body(it->decl), &why);
    if (it->c.rewinds && loop != NULL) {
        char text[256];
        (void)snprintf(text, sizeof text,
                       "the loop at %u keeps its memory: %s (%s at %u)",
                       loop->line, velo_lang_escape_reason_text(why.reason),
                       velo_lang_escape_reason_id(why.reason),
                       why.node != NULL ? why.node->line : loop->line);
        fc_fail(diags, it, failed, "rewinds=True", text);
    } else if (!it->c.rewinds && loop == NULL) {
        fc_fail(diags, it, failed, "rewinds=False",
                "every loop scope of it gets its rewind");
    }
}

/* `uses=`: the classes it reaches are within the named ones. */
static bool
fc_uses(velo_lang_reach_t *reach, const fc_item_t *it, fc_sink_t *diags,
        size_t *failed)
{
    velo_lang_uses_t u;
    if (!velo_lang_uses_of(reach, it->decl, &u)) {
        return false;
    }
    char want[96];
    char fact[112];
    velo_lang_uses_names(it->c.uses, want, sizeof want);
    (void)snprintf(fact, sizeof fact, "uses=%s", want);
    unsigned extra = u.classes & ~it->c.uses;
    if (extra != 0) {
        char got[96];
        char why[160];
        velo_lang_uses_names(extra, got, sizeof got);
        (void)snprintf(why, sizeof why, "it reaches %s", got);
        fc_fail(diags, it, failed, fact, why);
    } else if (u.incomplete) {
        char why[160];
        if (u.unknown != NULL) {
            (void)snprintf(why, sizeof why,
                           "cannot be proved: the walk does not follow the "
                           "call at %u:%u",
                           u.unknown->line, u.unknown->col);
        } else {
            (void)snprintf(why, sizeof why,
                           "cannot be proved: the walk does not follow every "
                           "callee");
        }
        fc_fail(diags, it, failed, fact, why);
    }
    return true;
}

/* Does the `fails=` value @p v (a name or a list) name @p n? */
static bool
fc_fails_names(const velo_ast_node_t *v, const char *n, uint32_t len)
{
    const bool list = v->kind == VELO_AST_LIST;
    const size_t count = list ? v->items.count : 1;
    for (size_t i = 0; i < count; i++) {
        const velo_ast_node_t *name = list ? v->items.items[i] : v;
        if (name->text_len == len && memcmp(name->text, n, len) == 0) {
            return true;
        }
    }
    return false;
}

/* `fails=`: the error half of the return type, an upper bound (each error
 * type it can fail with is named, by its bare name as `--facts` prints it).
 * Several errors are a synthesized sum whose variants are the errors, else
 * the half is the one error struct. */
static void
fc_fails(const fc_item_t *it, fc_sink_t *diags, size_t *failed)
{
    const velo_ast_node_t *d = it->decl;
    const velo_lang_type_t *t = d->a != NULL ? d->a->rtype : d->rtype;
    const velo_ast_node_t *e =
        t != NULL && t->kind == VELO_LT_ERRUNION ? t->sdecl : NULL;
    const bool union_of =
        e != NULL && e->kind == VELO_AST_SUM_DECL && e->op == VELO_TOK_KW_ERROR;
    const size_t n = e == NULL ? 0 : union_of ? e->items.count : 1;
    q_str_t extra = {0};
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *err = union_of ? e->items.items[i] : e;
        if (!fc_fails_names(it->c.fails, err->text, err->text_len)) {
            q_str_puts(&extra, extra.n != 0 ? ", " : "");
            q_str_put(&extra, err->text, err->text_len);
        }
    }
    if (extra.n != 0) {
        q_str_t fact = {0};
        q_str_t why = {0};
        const velo_ast_node_t *v = it->c.fails;
        const bool list = v->kind == VELO_AST_LIST;
        q_str_puts(&fact, list ? "fails=[" : "fails=");
        for (size_t i = 0; i < (list ? v->items.count : 1); i++) {
            const velo_ast_node_t *name = list ? v->items.items[i] : v;
            q_str_puts(&fact, i > 0 ? ", " : "");
            q_str_put(&fact, name->text, name->text_len);
        }
        q_str_puts(&fact, list ? "]" : "");
        q_str_puts(&why, "it can fail with ");
        q_str_put(&why, q_str_c(&extra), extra.n);
        fc_fail(diags, it, failed, q_str_c(&fact), q_str_c(&why));
        q_str_free(&fact);
        q_str_free(&why);
    }
    q_str_free(&extra);
}

/* The last source line @p d's subtree reaches: with `d->line`, the span a
 * decline record's line is matched against (q_native_of). */
static velo_ast_visit_t
fc_line_max(const velo_ast_node_t *n, void *ctx)
{
    uint32_t *max = ctx;
    if (n->line > *max) {
        *max = n->line;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* `: <decl>: <message>` of the first decline record in @p report, the one
 * that decided the program, onto @p out. */
static void
fc_first_decline(const char *report, q_str_t *out)
{
    const char *nl = strchr(report, '\n');
    size_t n = nl != NULL ? (size_t)(nl - report) : strlen(report);
    q_str_t name = {0};
    q_str_t msg = {0};
    if (q_record_str(report, n, "decl", &name) &&
        q_record_str(report, n, "message", &msg)) {
        q_str_puts(out, ", at '");
        q_str_put(out, q_str_c(&name), name.n);
        q_str_puts(out, "': ");
        q_str_put(out, q_str_c(&msg), msg.n);
    }
    q_str_free(&name);
    q_str_free(&msg);
}

/* Does @p program's main module declare `main`? */
static bool
fc_has_main(const velo_ast_node_t *program)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d != NULL && d->kind == VELO_AST_TASK_DECL && d->mod_id == 0 &&
            d->text_len == 4 && memcmp(d->text, "main", 4) == 0) {
            return true;
        }
    }
    return false;
}

/* `native=`: one run of the C backend, its C thrown away, its decline
 * records read per contract through q_native_of, the rule `--facts` uses.
 * Last: it ends the recorded types' window. */
static bool
fc_native(const velo_ast_node_t *program, const char *source_path,
          const fc_list_t *l, fc_sink_t *diags, size_t *failed)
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
    velo_lang_codegen_decline_report_set_stream(report, source_path);
    velo_lang_codegen_decline_report_mods(true);
    const bool lowered = velo_lang_codegen_c(program, c, &diag) == VELO_SUCCESS;
    velo_lang_codegen_decline_report_close();
    fclose(c);
    q_str_t records = {0};
    bool ok = fseek(report, 0, SEEK_SET) == 0 && q_str_read(&records, report);
    fclose(report);
    for (size_t i = 0; ok && i < l->n; i++) {
        const fc_item_t *it = &l->items[i];
        if (!it->c.has_native) {
            continue;
        }
        uint32_t last = it->decl->line;
        (void)velo_ast_visit(it->decl, fc_line_max, &last);
        q_str_t rows = {0};
        const q_native_t v =
            q_native_of(q_str_c(&records), lowered, it->decl, it->decl->line,
                        last, q_is_generated(it->decl), &rows);
        if (v == Q_NATIVE_DECLINED && it->c.native) {
            q_str_t text = {0};
            q_str_puts(&text, "the C backend declines it: ");
            q_str_put(&text, q_str_c(&rows), rows.n);
            fc_fail(diags, it, failed, "native=True", q_str_c(&text));
            q_str_free(&text);
        } else if (v == Q_NATIVE_UNDECIDED) {
            /* Lowered nothing: neither verdict is known, as `--facts` says. */
            q_str_t text = {0};
            q_str_puts(&text, "not decided: the program declined elsewhere");
            fc_first_decline(q_str_c(&records), &text);
            fc_fail(diags, it, failed,
                    it->c.native ? "native=True" : "native=False",
                    q_str_c(&text));
            q_str_free(&text);
        } else if (v == Q_NATIVE_LOWERED && !it->c.native) {
            fc_fail(diags, it, failed, "native=False",
                    "the C backend lowers it");
        }
        ok = !rows.oom;
        q_str_free(&rows);
    }
    ok = ok && !records.oom;
    q_str_free(&records);
    return ok;
}

size_t
velo_lang_facts_check(const velo_ast_node_t *program, const char *source_path,
                      velo_lang_diag_list_t *diags)
{
    return velo_lang_facts_check_each(program, source_path, diags, NULL, NULL);
}

size_t
velo_lang_facts_check_each(const velo_ast_node_t *program,
                           const char *source_path,
                           velo_lang_diag_list_t *diags,
                           velo_lang_facts_fail_fn on_fail, void *ctx)
{
    fc_sink_t sink = {diags, on_fail, ctx};
    fc_list_t l = {0};
    fc_collect(program, &l);
    if (l.oom) {
        free(l.items);
        return (size_t)-1;
    }
    size_t failed = 0;
    bool ok = true;
    bool any_native = false;
    velo_lang_reach_t *reach = NULL;
    for (size_t i = 0; ok && i < l.n; i++) {
        const fc_item_t *it = &l.items[i];
        any_native = any_native || it->c.has_native;
        if (it->c.has_parks) {
            ok = fc_parks(program, it, &sink, &failed);
        }
        if (ok && it->c.has_rewinds) {
            fc_rewinds(program, it, &sink, &failed);
        }
        if (ok && it->c.has_fails) {
            fc_fails(it, &sink, &failed);
        }
        if (ok && it->c.has_uses) {
            if (reach == NULL) {
                reach = velo_lang_reach_create(program);
            }
            ok = reach != NULL && fc_uses(reach, it, &sink, &failed);
        }
    }
    velo_lang_reach_destroy(reach);
    const bool no_main = !fc_has_main(program);
    if (ok && no_main) {
        /* A unit with no main has no whole-program verdict: `native=` is
         * checked where a program imports it, and `uses=` and `rewinds=` are
         * judged over this module alone, as `--facts` labels them. */
        for (size_t i = 0; i < l.n; i++) {
            char name[160];
            fc_name(&l.items[i], name, sizeof name);
            if (l.items[i].c.has_native) {
                (void)velo_lang_diag_add(
                    diags, VELO_LANG_SEVERITY_NOTE, VELO_SUCCESS,
                    l.items[i].c.at->line, l.items[i].c.at->col,
                    "@facts[native=...] is not checked for '%s': a unit with "
                    "no main has no whole-program verdict",
                    name);
            }
            if (l.items[i].c.has_uses) {
                (void)velo_lang_diag_add(
                    diags, VELO_LANG_SEVERITY_NOTE, VELO_SUCCESS,
                    l.items[i].c.at->line, l.items[i].c.at->col,
                    "@facts[uses=...] of '%s' is judged as this module "
                    "alone: an importer may hand it satisfiers and task "
                    "values this module does not have",
                    name);
            }
            if (l.items[i].c.has_rewinds) {
                (void)velo_lang_diag_add(
                    diags, VELO_LANG_SEVERITY_NOTE, VELO_SUCCESS,
                    l.items[i].c.at->line, l.items[i].c.at->col,
                    "@facts[rewinds=...] of '%s' is judged as this module "
                    "alone: a task another module calls is no region root "
                    "in the importing program",
                    name);
            }
        }
    } else if (ok && any_native) {
        ok = fc_native(program, source_path, &l, &sink, &failed);
    }
    free(l.items);
    return ok ? failed : (size_t)-1;
}
