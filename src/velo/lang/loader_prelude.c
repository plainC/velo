/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file loader_prelude.c
 * @brief The implicit prelude of the module loader: which of its
 *        declarations a program reaches (prelude_select.h), loading that
 *        part, and the synthetic `from prelude import ...` each module gets.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_module_path_head */
#include "velo/lang/loader.h"
#include "velo/lang/loader_internal.h"
#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPERS */
#include "velo/lang/prelude_select.h"
#include "velo/lang/prelude_tokens.h"

static bool
name_is(const velo_ast_node_t *n, const char *text, uint32_t len)
{
    return n->text_len == len && memcmp(n->text, text, len) == 0;
}

/* Does module @p f already bind @p name at top level, by declaring it or by an
 * explicit import (named, aliased, a `*` import of a module declaring it, or a
 * dotted qualifier)? Such a name is left out of its implicit prelude import:
 * the module's own binding shadows the prelude's. */
static bool
module_binds(const load_ctx_t *ctx, size_t f, const char *name, uint32_t len)
{
    const velo_ast_node_t *ast = ctx->files[f].ast;
    if (loader_module_declares(ast, name, len)) {
        return true;
    }
    for (size_t i = 0; i < ast->items.count; i++) {
        const velo_ast_node_t *imp = ast->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || imp->derived) {
            continue;
        }
        if (imp->flag) {
            const char *q = NULL;
            uint32_t qlen = 0;
            velo_ast_import_qualifier(imp, &q, &qlen);
            /* A package qualifier `gpu.cuda` binds its head `gpu`. */
            uint32_t head = velo_ast_module_path_head(q, qlen);
            if (head > 0) {
                qlen = head;
            }
            if (qlen == len && memcmp(q, name, len) == 0) {
                return true;
            }
            continue;
        }
        if (imp->items.count == 0) {
            if (loader_module_declares(ctx->files[imp->import_from].ast, name,
                                       len)) {
                return true;
            }
            continue;
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            if (name_is(nm->a != NULL ? nm->a : nm, name, len)) {
                return true;
            }
        }
    }
    return false;
}

/* Is @p d a declaration the prelude exports (a public top-level name)? */
static bool
prelude_exports(const velo_ast_node_t *d)
{
    return (d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
            d->kind == VELO_AST_PROTOCOL_DECL ||
            d->kind == VELO_AST_ENUM_DECL || d->kind == VELO_AST_SUM_DECL ||
            d->kind == VELO_AST_REFINE_DECL ||
            d->kind == VELO_AST_CONST_DECL) &&
           !velo_ast_name_is_private(d->text, d->text_len);
}

/* Append a fresh item naming prelude declaration @p real to @p imp, aliased
 * as @p alias when it is non-NULL. Texts are borrowed. */
static bool
prelude_import_item(velo_ast_node_t *imp, const char *real, uint32_t real_len,
                    const char *alias, uint32_t alias_len)
{
    velo_ast_node_t *nm = calloc(1, sizeof(*nm));
    velo_ast_node_t *as = NULL;
    if (alias != NULL) {
        as = calloc(1, sizeof(*as));
        if (as == NULL) {
            free(nm);
            return false;
        }
        as->kind = VELO_AST_IDENT;
        as->line = 1;
        as->col = 1;
        as->text = alias;
        as->text_len = alias_len;
    }
    if (nm == NULL || !loader_list_append(&imp->items, nm)) {
        free(nm);
        free(as);
        return false;
    }
    nm->kind = VELO_AST_IDENT;
    nm->line = 1;
    nm->col = 1;
    nm->text = real;
    nm->text_len = real_len;
    nm->a = as;
    return true;
}

/* The prelude's declaration named @p name, or NULL. */
static const velo_ast_node_t *
prelude_decl(const velo_ast_node_t *pre, const char *name, uint32_t len)
{
    for (size_t i = 0; i < pre->items.count; i++) {
        const velo_ast_node_t *d = pre->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && name_is(d, name, len)) {
            return d;
        }
    }
    return NULL;
}

/* One row of VELO_PRELUDE_HELPERS: the helper's declared name and the
 * spelling a checker dispatch calls it by. */
typedef struct {
    const char *real;
    const char *alias;
} prelude_helper_t;

#define PRELUDE_HELPER_ROW(name, triggers)                                     \
    {"_" #name, VELO_PRELUDE_HELPER(name)},
static const prelude_helper_t k_prelude_helpers[] = {
    VELO_PRELUDE_HELPERS(PRELUDE_HELPER_ROW)};
#undef PRELUDE_HELPER_ROW

/* Append to module @p f's AST the implicit `from prelude import <names>`: one
 * IMPORT node (`derived` marks it synthetic) naming every prelude export the
 * module does not bind itself, then every dispatch helper the prelude was
 * read with under its reserved alias (velo/lang/prelude.h), which no module
 * can bind or shadow; none when that names nothing. The node
 * and its items are owned by the module's AST; their texts borrow the
 * prelude's token source, which outlives every AST (velo_lang_loaded_free),
 * or a string literal. False when out of memory. */
static bool
add_prelude_import(load_ctx_t *ctx, size_t f, size_t p)
{
    const velo_ast_node_t *pre = ctx->files[p].ast;
    velo_ast_node_t *imp = calloc(1, sizeof(*imp));
    if (imp == NULL) {
        return false;
    }
    imp->kind = VELO_AST_IMPORT;
    imp->line = 1;
    imp->col = 1;
    imp->text = PRELUDE_NAME;
    imp->text_len = (uint32_t)(sizeof(PRELUDE_NAME) - 1);
    imp->derived = true;
    imp->import_from = (uint16_t)p;
    bool ok = true;
    for (size_t i = 0; ok && i < pre->items.count; i++) {
        const velo_ast_node_t *d = pre->items.items[i];
        if (prelude_exports(d) && !module_binds(ctx, f, d->text, d->text_len)) {
            ok = prelude_import_item(imp, d->text, d->text_len, NULL, 0);
        }
    }
    for (size_t h = 0;
         ok && h < sizeof k_prelude_helpers / sizeof k_prelude_helpers[0];
         h++) {
        const prelude_helper_t *row = &k_prelude_helpers[h];
        uint32_t len = (uint32_t)strlen(row->real);
        if (prelude_decl(pre, row->real, len) != NULL) {
            ok = prelude_import_item(imp, row->real, len, row->alias,
                                     (uint32_t)strlen(row->alias));
        }
    }
    if (ok && imp->items.count == 0) {
        velo_ast_free(imp); /* an empty item list would read as `*` */
        return true;
    }
    if (!ok || !loader_list_append(&ctx->files[f].ast->items, imp)) {
        velo_ast_free(imp);
        return false;
    }
    return true;
}

/* Does the prelude declare every dispatch helper? A missing one is a build
 * defect, reported once at load rather than as an unresolved call. */
static const char *
prelude_missing_helper(const velo_ast_node_t *pre)
{
    for (size_t h = 0;
         h < sizeof k_prelude_helpers / sizeof k_prelude_helpers[0]; h++) {
        const char *real = k_prelude_helpers[h].real;
        if (prelude_decl(pre, real, (uint32_t)strlen(real)) == NULL) {
            return real;
        }
    }
    return NULL;
}

static velo_error_code_t
prelude_missing(velo_lang_eval_diag_t *diag, const char *missing)
{
    char msg[128];
    snprintf(msg, sizeof msg, "the prelude does not declare its helper '%s'",
             missing);
    loader_diag_set(diag, VELO_ERROR_LANG_NAME, 0, 0, msg);
    return VELO_ERROR_LANG_NAME;
}

/* Choose what of the prelude the loaded modules reach (prelude_select.h)
 * and, unless that is nothing, lex it into @p toks cut down to the choice.
 * A fresh token table is chosen over in place, so a program that reaches
 * nothing copies no token. */
static velo_error_code_t
choose_prelude(load_ctx_t *ctx, velo_token_list_t *toks,
               velo_prelude_needs_t *needs, velo_lang_eval_diag_t *diag)
{
    memset(toks, 0, sizeof *toks);
    const char *src = loader_stdlib_source_for_path(PRELUDE_PATH);
    size_t len = src != NULL ? strlen(src) : 0;
    bool table = velo_lang_prelude_tokens_fresh(src, len);
    velo_error_code_t rc = VELO_SUCCESS;
    if (!table) {
        rc = loader_read_module_tokens(ctx, PRELUDE_PATH, toks, diag);
        if (rc != VELO_SUCCESS) {
            return rc;
        }
    }
    const velo_prelude_tokens_t pre =
        table
            ? (velo_prelude_tokens_t){.rows = velo_lang_prelude_toks,
                                      .source = src,
                                      .count = velo_lang_prelude_tok_count,
                                      .ranges = velo_lang_prelude_ranges,
                                      .nranges = velo_lang_prelude_range_count}
            : (velo_prelude_tokens_t){.toks = toks->tokens,
                                      .count = toks->count};
    const velo_token_list_t **mods =
        (const velo_token_list_t **)malloc(ctx->count * sizeof *mods);
    velo_prelude_choice_t choice = {0};
    const char *missing = NULL;
    rc = mods != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
    for (size_t f = 0; rc == VELO_SUCCESS && f < ctx->count; f++) {
        mods[f] = &ctx->files[f].toks;
    }
    if (rc == VELO_SUCCESS) {
        rc =
            velo_lang_prelude_choose(&pre, mods, ctx->count, &choice, &missing);
    }
    free((void *)mods);
    *needs = choice.needs;
    if (rc == VELO_SUCCESS && table && *needs != VELO_PRELUDE_NEEDS_NONE) {
        rc = loader_read_module_tokens(ctx, PRELUDE_PATH, toks, diag);
    }
    if (rc == VELO_SUCCESS) {
        velo_lang_prelude_choice_apply(&choice, toks);
    }
    velo_lang_prelude_choice_destroy(&choice);
    if (rc != VELO_SUCCESS || *needs == VELO_PRELUDE_NEEDS_NONE) {
        velo_token_list_destroy(toks);
    }
    if (rc == VELO_ERROR_LANG_NAME && missing != NULL) {
        return prelude_missing(diag, missing);
    }
    if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        loader_diag_set(diag, rc, 0, 0, "out of memory");
    }
    return rc;
}

/* Load the prelude, or the part of it the program reaches (none at all when
 * it reaches nothing; the whole of it when a module imports it), and give
 * every OTHER module its implicit import. Runs after the whole import graph
 * is loaded, because the choice reads every module's tokens and a module's
 * shadow set reads the modules its `*` imports name. */
velo_error_code_t
loader_load_prelude(load_ctx_t *ctx, velo_lang_eval_diag_t *diag)
{
    velo_token_list_t toks;
    velo_prelude_needs_t needs = VELO_PRELUDE_NEEDS_ALL;
    if (loader_find_loaded(ctx, PRELUDE_PATH) < 0) {
        velo_error_code_t rc = choose_prelude(ctx, &toks, &needs, diag);
        if (rc != VELO_SUCCESS || needs == VELO_PRELUDE_NEEDS_NONE) {
            return rc;
        }
        ctx->prelude_toks = &toks;
    }
    char *path = malloc(sizeof(PRELUDE_PATH));
    if (path == NULL) {
        if (ctx->prelude_toks != NULL) {
            velo_token_list_destroy(ctx->prelude_toks);
            ctx->prelude_toks = NULL;
        }
        loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    memcpy(path, PRELUDE_PATH, sizeof(PRELUDE_PATH));
    velo_error_code_t rc = loader_load_one(ctx, path, diag); /* frees path */
    if (rc != VELO_SUCCESS) {
        return rc;
    }
    int p = loader_find_loaded(ctx, PRELUDE_PATH);
    assert(p >= 0);
    if (p < 0) {
        loader_diag_set(diag, VELO_ERROR_LANG_NAME, 0, 0,
                        "the prelude was not registered by the loader");
        return VELO_ERROR_LANG_NAME;
    }
    /* A chosen part was checked against every helper row by the choice. */
    const char *missing = needs == VELO_PRELUDE_NEEDS_ALL
                              ? prelude_missing_helper(ctx->files[p].ast)
                              : NULL;
    if (missing != NULL) {
        return prelude_missing(diag, missing);
    }
    for (size_t f = 0; f < ctx->count; f++) {
        if (f == (size_t)p) {
            continue;
        }
        if (!add_prelude_import(ctx, f, (size_t)p)) {
            loader_diag_set(diag, VELO_ERROR_OUT_OF_MEMORY, 0, 0,
                            "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    return VELO_SUCCESS;
}
