/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* --slice: one declaration's source and the signatures of what it uses, read
 * off the checker's stamps (resolved_decl, named_decl, a receiver's rtype),
 * never by a name search. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/query.h"
#include "velo/lang/type.h"

#include "query_internal.h"

/* One used declaration. */
typedef struct {
    q_str_t name;
    q_str_t signature;
    uint32_t line;
} q_use_t;

typedef struct {
    const q_session_t *s;
    q_use_t *uses;
    size_t n;
    size_t cap;
    bool oom;
    const velo_ast_node_t *self; /* the declaration sliced: never its own use */
} q_uses_t;

static void
use_add(q_uses_t *u, const velo_ast_node_t *d, const velo_ast_node_t *owner)
{
    if (owner == NULL && d->static_of != NULL) {
        owner = d->static_of; /* a hoisted `@staticmethod`: `P.make` */
    }
    /* A top-level declaration with no source is the prelude's, like a
     * builtin: no line of any module spells it. */
    if (d == u->self || d->text == NULL ||
        (owner == NULL && q_is_generated(d))) {
        return;
    }
    q_use_t use = {.line = d->line};
    const char *name;
    uint32_t len;
    q_module_name(u->s->loaded.merged, d->mod_id, u->s->module, &use.name);
    q_str_put(&use.name, ".", 1);
    if (owner != NULL) {
        q_source_name(owner, &name, &len);
        q_str_put(&use.name, name, len);
        q_str_put(&use.name, ".", 1);
    }
    q_source_name(d, &name, &len);
    q_str_put(&use.name, name, len);
    for (size_t i = 0; i < u->n; i++) {
        if (strcmp(q_str_c(&u->uses[i].name), q_str_c(&use.name)) == 0) {
            q_str_free(&use.name);
            return; /* two instantiations of one source declaration */
        }
    }
    if (q_is_generated(d)) {
        q_signature_of_ast(d, &use.signature);
    } else {
        const velo_token_list_t *toks =
            velo_lang_loaded_tokens(&u->s->loaded, d->mod_id);
        if (toks != NULL) {
            q_signature(toks, q_decl_token(toks, d->line), &use.signature);
        }
    }
    if (u->n == u->cap) {
        size_t cap = u->cap != 0 ? u->cap * 2 : 16;
        q_use_t *grown = realloc(u->uses, cap * sizeof(*grown));
        if (grown == NULL) {
            u->oom = true;
            q_str_free(&use.name);
            q_str_free(&use.signature);
            return;
        }
        u->uses = grown;
        u->cap = cap;
    }
    u->uses[u->n++] = use;
}

/* The method a `recv.name(...)` call reaches, from the receiver's stamp. */
static void
use_method(q_uses_t *u, const velo_ast_node_t *attr)
{
    const velo_ast_node_t *recv = attr->a;
    if (recv == NULL || recv->rtype == NULL || recv->rtype->sdecl == NULL) {
        return;
    }
    const velo_ast_node_t *type = recv->rtype->sdecl;
    if (type->b == NULL) {
        return;
    }
    for (size_t i = 0; i < type->b->items.count; i++) {
        const velo_ast_node_t *m = type->b->items.items[i];
        if (m->kind == VELO_AST_TASK_DECL && m->text_len == attr->text_len &&
            memcmp(m->text, attr->text, m->text_len) == 0) {
            use_add(u, m, type);
            return;
        }
    }
}

static void
uses_walk(q_uses_t *u, const velo_ast_node_t *n)
{
    if (n == NULL || n->tparam_spelled) {
        return;
    }
    const velo_ast_node_t *r = n->resolved_decl;
    if (r != NULL &&
        (r->kind == VELO_AST_TASK_DECL || r->kind == VELO_AST_STRUCT_DECL ||
         r->kind == VELO_AST_ENUM_DECL)) {
        use_add(u, r, NULL);
    }
    if (n->named_decl != NULL) {
        use_add(u, n->named_decl, NULL);
    }
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_ATTR) {
        use_method(u, n->a);
    }
    if (velo_ast_is_chain(n)) {
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            u->oom = true;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            uses_walk(u, kids[i]);
        }
        free((void *)kids);
        return;
    }
    uses_walk(u, n->a);
    uses_walk(u, n->b);
    uses_walk(u, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        uses_walk(u, n->items.items[i]);
    }
    for (size_t i = 0; i < n->spelled_args.count; i++) {
        uses_walk(u, n->spelled_args.items[i]);
    }
}

static int
use_cmp(const void *a, const void *b)
{
    q_use_t *x = (q_use_t *)a;
    q_use_t *y = (q_use_t *)b;
    return strcmp(q_str_c(&x->name), q_str_c(&y->name));
}

/* The source lines [first, last], verbatim. */
static void
source_lines(const q_session_t *s, uint32_t first, uint32_t last, q_str_t *out)
{
    const char *p = s->toks.source;
    const char *end = p + s->toks.source_len;
    for (uint32_t l = 1; p < end && l <= last; l++) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *stop = nl != NULL ? nl + 1 : end;
        if (l >= first) {
            q_str_put(out, p, (size_t)(stop - p));
        }
        p = stop;
    }
}

int
q_print_slice(q_session_t *s, const q_item_t *item, bool json, FILE *out)
{
    q_str_t body = {0};
    uint32_t first = item->first_line;
    uint32_t last = item->line;
    if (!item->generated) {
        size_t i = q_decl_token(&s->toks, item->line);
        last = q_decl_end_line(&s->toks, i);
        source_lines(s, first, last, &body);
    } else {
        q_str_put(&body, q_str_c(&item->signature), item->signature.n);
        q_str_puts(&body, "\n");
    }

    q_uses_t u = {.s = s};
    q_decl_t found[Q_MAX_INSTANCES];
    size_t nfound = q_find_checked(s, item, found, Q_MAX_INSTANCES);
    for (size_t i = 0; i < nfound; i++) {
        u.self = found[i].decl;
        uses_walk(&u, found[i].decl);
        if (found[i].decl->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        /* Its static methods' bodies were hoisted out of it. */
        const velo_ast_list_t *top = &s->loaded.merged->items;
        for (size_t k = 0; k < top->count; k++) {
            if (top->items[k]->static_of == found[i].decl) {
                uses_walk(&u, top->items[k]);
            }
        }
    }
    if (u.n != 0) {
        qsort(u.uses, u.n, sizeof(*u.uses), use_cmp);
    }

    /* `resolved` tells "calls nothing" from "the checker cannot say". */
    const bool member =
        strcmp(item->kind, "field") == 0 || strcmp(item->kind, "member") == 0;
    const char *state = member ? "not applicable"
                        : s->types == NULL
                            ? "unavailable: the module has errors"
                        : nfound == 0 ? "unavailable: never instantiated"
                                      : "resolved";
    if (json) {
        fputc('{', out);
        q_json_header(s, out);
        fputs("\"name\":", out);
        q_json_str(out, item->name, item->name_len);
        fprintf(out, ",\"line\":%u,\"end_line\":%u,\"source\":", first, last);
        q_json_str(out, q_str_c(&body), body.n);
        fputs(",\"uses_state\":", out);
        q_json_str(out, state, strlen(state));
        fputs(",\"uses\":[", out);
        for (size_t i = 0; i < u.n; i++) {
            fputs(i != 0 ? ",{\"name\":" : "{\"name\":", out);
            q_json_str(out, q_str_c(&u.uses[i].name), u.uses[i].name.n);
            fprintf(out, ",\"line\":%u,\"signature\":", u.uses[i].line);
            q_json_str(out, q_str_c(&u.uses[i].signature),
                       u.uses[i].signature.n);
            fputc('}', out);
        }
        fputs("]}\n", out);
    } else {
        q_text_header(s, out);
        fprintf(out, "lines %u-%u\n", first, last);
        fputs(q_str_c(&body), out);
        if (strcmp(state, "resolved") != 0) {
            fprintf(out, "uses: %s\n", state);
        } else {
            fprintf(out, "uses: %zu\n", u.n);
        }
        for (size_t i = 0; i < u.n; i++) {
            fprintf(out, "%s: %s  # %u\n", q_str_c(&u.uses[i].name),
                    q_str_c(&u.uses[i].signature), u.uses[i].line);
        }
    }
    for (size_t i = 0; i < u.n; i++) {
        q_str_free(&u.uses[i].name);
        q_str_free(&u.uses[i].signature);
    }
    free(u.uses);
    q_str_free(&body);
    return s->broken ? VELO_QUERY_EXIT_BROKEN : VELO_QUERY_EXIT_OK;
}
