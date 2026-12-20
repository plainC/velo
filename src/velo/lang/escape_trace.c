/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_trace.c
 * @brief `--why-not-rewind`: the scoped-pool predicate's verdict for every
 *        CALL, loop and generator-instance scope of a program
 *        (escape.h's velo_lang_scope_trace).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/lang/escape.h"
#include "velo/lang/escape_internal.h"

/* One loop scope's verdict: @p loop's scope of @p kind, refused (@p escaped,
 * with @p why) or not (@p carries the bindings it carries). True stops the
 * walk. */
typedef bool (*scope_fn)(void *ctx, const velo_ast_node_t *loop,
                         velo_lang_scope_kind_t kind, bool escaped,
                         const velo_lang_escape_why_t *why,
                         const velo_lang_scope_carries_t *carries);

/* THE ENUMERATION of @p decl's loop scopes: every `for`/`while` an iteration
 * scope, a `for` over a generator call an instance scope too, in source
 * order, each judged once. True when @p fn stopped it. */
static bool
scope_each(const velo_ast_node_t *prog, const velo_ast_node_t *decl,
           const velo_ast_node_t *n, scope_fn fn, void *ctx)
{
    if (n == NULL) {
        return false;
    }
    if (n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) {
        for (int k = 0; k < 2; k++) {
            velo_lang_scope_kind_t kind =
                k == 0 ? VELO_LANG_SCOPE_ITERATION : VELO_LANG_SCOPE_INSTANCE;
            if (kind == VELO_LANG_SCOPE_INSTANCE &&
                (n->kind != VELO_AST_FOR || n->is_parallel ||
                 escape_lazy_pull_decl(n->b) == NULL)) {
                continue;
            }
            velo_lang_escape_why_t why;
            velo_lang_scope_carries_t carries = {.count = 0};
            bool e = velo_lang_scope_value_escapes_carrying(prog, decl, n, kind,
                                                            &why, &carries);
            if (fn(ctx, n, kind, e, &why, &carries)) {
                return true;
            }
        }
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop (an allocation
         * failure just ends the walk here). */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            return false;
        }
        bool stop = false;
        for (size_t i = 0; !stop && i < nk; i++) {
            stop = scope_each(prog, decl, kids[i], fn, ctx);
        }
        free((void *)kids);
        return stop;
    }
    if (scope_each(prog, decl, n->a, fn, ctx) ||
        scope_each(prog, decl, n->b, fn, ctx) ||
        scope_each(prog, decl, n->c, fn, ctx)) {
        return true;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (scope_each(prog, decl, n->items.items[i], fn, ctx)) {
            return true;
        }
    }
    return false;
}

typedef struct {
    const velo_ast_node_t *prog;
    const velo_ast_node_t *decl;
    const velo_ast_node_t *owner;
    FILE *out;
    size_t count;
} trace_ctx_t;

static bool
trace_scope(void *ctx, const velo_ast_node_t *n, velo_lang_scope_kind_t kind,
            bool e, const velo_lang_escape_why_t *why,
            const velo_lang_scope_carries_t *carries)
{
    trace_ctx_t *t = ctx;
    FILE *out = t->out;
    const velo_ast_node_t *owner = t->owner;
    fprintf(out, "scope: ");
    if (owner != NULL) {
        fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
    }
    /* A rewrite's worker is keyed by its source task. */
    const velo_ast_node_t *src = velo_ast_source_task(t->decl);
    fprintf(out, "%.*s@%u %s %s: ", (int)src->text_len, src->text, n->line,
            n->kind == VELO_AST_FOR ? "for" : "while",
            kind == VELO_LANG_SCOPE_ITERATION ? "iteration" : "instance");
    if (!e) {
        /* An iteration scope the exit plan does not give (the one rule,
         * ep_on_loop): the verdict names why there is none. */
        fprintf(out, "eligible%s\n",
                kind == VELO_LANG_SCOPE_ITERATION &&
                        velo_lang_loop_scope_mints_nothing(t->prog, t->decl, n)
                    ? " (mints nothing: no scope)"
                    : "");
        /* its own line, so a reader keyed on "scope:" rows and their verdict
         * is unchanged */
        for (uint32_t k = 0; k < carries->count; k++) {
            fprintf(out, "carry: ");
            if (owner != NULL) {
                fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
            }
            const velo_lang_scope_carry_t *cy = &carries->at[k];
            const velo_ast_node_t *fa = cy->field;
            fprintf(out, "%.*s@%u %s: %.*s", (int)src->text_len, src->text,
                    n->line, n->kind == VELO_AST_FOR ? "for" : "while",
                    (int)cy->len, cy->name);
            for (uint32_t s = 0; fa != NULL && s < cy->npath; s++) {
                fprintf(out, ".%.*s", (int)cy->path[s]->text_len,
                        cy->path[s]->text);
            }
            fprintf(out, "%s%.*s\n", fa != NULL ? "." : "",
                    fa != NULL ? (int)fa->text_len : 0,
                    fa != NULL ? fa->text : "");
        }
    } else {
        /* A rewrite's worker is named as its source task. */
        const velo_ast_node_t *wd =
            velo_ast_source_task(why->decl != NULL ? why->decl : t->decl);
        fprintf(out, "escape: %s at %.*s@%u: %s\n",
                velo_lang_escape_reason_id(why->reason), (int)wd->text_len,
                wd->text, why->node != NULL ? why->node->line : n->line,
                velo_lang_escape_reason_text(why->reason));
    }
    t->count++;
    return false;
}

static void
trace_loops(const velo_ast_node_t *prog, const velo_ast_node_t *decl,
            const velo_ast_node_t *owner, const velo_ast_node_t *n, FILE *out,
            size_t *count)
{
    trace_ctx_t t = {
        .prog = prog, .decl = decl, .owner = owner, .out = out, .count = 0};
    (void)scope_each(prog, decl, n, trace_scope, &t);
    *count += t.count;
}

typedef struct {
    const velo_ast_node_t *loop;
    velo_lang_escape_why_t why;
} refusal_ctx_t;

static bool
first_refusal(void *ctx, const velo_ast_node_t *n, velo_lang_scope_kind_t kind,
              bool e, const velo_lang_escape_why_t *why,
              const velo_lang_scope_carries_t *carries)
{
    (void)kind;
    (void)carries;
    refusal_ctx_t *r = ctx;
    if (!e) {
        return false;
    }
    r->loop = n;
    r->why = *why;
    return true;
}

const velo_ast_node_t *
velo_lang_scope_first_refusal(const velo_ast_node_t *program,
                              const velo_ast_node_t *decl,
                              velo_lang_escape_why_t *why)
{
    refusal_ctx_t r = {.loop = NULL};
    if (program == NULL || decl == NULL ||
        !scope_each(program, decl, decl->b, first_refusal, &r)) {
        return NULL;
    }
    if (why != NULL) {
        *why = r.why;
    }
    return r.loop;
}

static bool
traceable(const velo_ast_node_t *d, uint16_t mod_id)
{
    return d != NULL && d->kind == VELO_AST_TASK_DECL && d->b != NULL &&
           d->mod_id == mod_id && !velo_ast_decl_is_generic(d);
}

/* @p decl's CALL scope row (a generator has none: its scope is the
 * instance its driving loop holds). Its own `call:` prefix, so a reader
 * keyed on the loops' `scope:` rows is unchanged. */
static void
trace_call(const velo_ast_node_t *prog, const velo_ast_node_t *decl,
           const velo_ast_node_t *owner, FILE *out, size_t *count)
{
    if (decl->is_generator) {
        return;
    }
    velo_lang_escape_why_t why;
    bool e = velo_lang_call_scope_escapes(prog, decl, &why);
    fprintf(out, "call: ");
    if (owner != NULL) {
        fprintf(out, "%.*s.", (int)owner->text_len, owner->text);
    }
    /* A rewrite's worker is keyed by its source task. */
    const velo_ast_node_t *src = velo_ast_source_task(decl);
    fprintf(out, "%.*s@%u: ", (int)src->text_len, src->text, decl->line);
    if (!e) {
        fprintf(out, "eligible%s\n",
                velo_lang_call_scope_mints_nothing(prog, decl)
                    ? " (mints nothing)"
                : velo_lang_call_scope_carries_result(decl) ? " (result copied)"
                                                            : "");
    } else {
        const velo_ast_node_t *wd =
            velo_ast_source_task(why.decl != NULL ? why.decl : decl);
        fprintf(out, "escape: %s at %.*s@%u: %s\n",
                velo_lang_escape_reason_id(why.reason), (int)wd->text_len,
                wd->text, why.node != NULL ? why.node->line : decl->line,
                velo_lang_escape_reason_text(why.reason));
    }
    (*count)++;
}

size_t
velo_lang_scope_trace(const velo_ast_node_t *program, uint16_t mod_id,
                      FILE *out)
{
    size_t count = 0;
    if (program == NULL || out == NULL) {
        return 0;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        /* A task whose body moved to a worker reports as that worker. */
        if (traceable(d, mod_id) && velo_ast_body_worker(d) == NULL) {
            trace_call(program, d, NULL, out, &count);
            trace_loops(program, d, NULL, d->b, out, &count);
        } else if (d != NULL &&
                   (d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->mod_id == mod_id && d->b != NULL &&
                   !velo_ast_decl_is_generic(d)) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (traceable(m, mod_id)) {
                    trace_call(program, m, d, out, &count);
                    trace_loops(program, m, d, m->b, out, &count);
                }
            }
        }
    }
    return count;
}
