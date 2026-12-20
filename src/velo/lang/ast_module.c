/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_module.c
 * @brief The package module-path fold (docs/packages-design.md section 3):
 * `gpu.cuda.launch` becomes qualifier `gpu.cuda`, member `launch`; and the
 * lowering of a statement `time.sleep(d)` into the timer park.
 */

#include "velo/lang/ast_module.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h" /* VELO_TOK_STAR */
#include "velo/text_out.h"

uint32_t
velo_ast_module_path_head(const char *text, uint32_t len)
{
    const char *dot = text != NULL ? memchr(text, '.', len) : NULL;
    return dot != NULL ? (uint32_t)(dot - text) : 0;
}

bool
velo_ast_module_path_space(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\\';
}

void
velo_ast_import_c_path(const velo_ast_node_t *imp, const char **text,
                       uint32_t *len)
{
    if (imp->c_path != NULL) {
        *text = imp->c_path;
        *len = imp->c_path_len;
        return;
    }
    *text = imp->text;
    *len = imp->text_len;
}

/* The dotted import qualifiers the fold matches against. */
typedef struct {
    const char **q;
    uint32_t *qlen;
    size_t n;
} module_path_fold_t;

/* Does the chain under @p n (ATTRs down to an IDENT) spell @p q exactly? */
static bool
attr_chain_spells(const velo_ast_node_t *n, const char *q, uint32_t qlen)
{
    uint32_t end = qlen;
    while (n->kind == VELO_AST_ATTR && n->a != NULL) {
        if (n->text == NULL || n->text_len + 1 > end ||
            memcmp(q + end - n->text_len, n->text, n->text_len) != 0 ||
            q[end - n->text_len - 1] != '.') {
            return false;
        }
        end -= n->text_len + 1;
        n = n->a;
    }
    return n->kind == VELO_AST_IDENT && n->text != NULL && n->text_len == end &&
           memcmp(q, n->text, end) == 0;
}

/* @p text with its whitespace dropped equals @p q? (A written module path
 * may hold whitespace around its dots: `gpu . cuda`.) */
static bool
path_spells(const char *text, uint32_t len, const char *q, uint32_t qlen)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < len; i++) {
        char ch = text[i];
        if (velo_ast_module_path_space(ch)) {
            continue;
        }
        if (k >= qlen || q[k] != ch) {
            return false;
        }
        k++;
    }
    return k == qlen;
}

/* Re-point the written module path @p n (a TYPE qualifier or a pattern's
 * module IDENT) at the qualifier it spells, if any. */
static void
fold_written_path(const module_path_fold_t *f, velo_ast_node_t *n)
{
    for (size_t k = 0; k < f->n; k++) {
        if (path_spells(n->text, n->text_len, f->q[k], f->qlen[k])) {
            n->text = f->q[k];
            n->text_len = f->qlen[k];
            return;
        }
    }
}

static velo_ast_visit_t
fold_module_path_visit(velo_ast_node_t **slot, void *ctx)
{
    const module_path_fold_t *f = ctx;
    velo_ast_node_t *n = *slot;
    if (n->kind == VELO_AST_IMPORT) {
        return VELO_AST_VISIT_SKIP;
    }
    /* A TYPE's module qualifier (a TYPE) or a struct pattern's (an IDENT). */
    if (n->a != NULL && n->a->text != NULL &&
        ((n->kind == VELO_AST_TYPE && n->a->kind == VELO_AST_TYPE) ||
         (n->kind == VELO_AST_PATTERN && n->a->kind == VELO_AST_IDENT))) {
        fold_written_path(f, n->a);
    }
    if (n->kind != VELO_AST_ATTR || n->a == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    /* Visited outermost first, so the first chain that matches is the
     * longest: `gpu.cuda.launch` is tried before `gpu.cuda`. */
    for (size_t k = 0; k < f->n; k++) {
        if (attr_chain_spells(n, f->q[k], f->qlen[k])) {
            velo_ast_free(n->a);
            n->a = NULL;
            n->kind = VELO_AST_IDENT;
            n->text = f->q[k];
            n->text_len = f->qlen[k];
            return VELO_AST_VISIT_SKIP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

void
velo_ast_fold_module_paths(velo_ast_node_t **root, const velo_ast_node_t *scope,
                           int mod)
{
    if (root == NULL || *root == NULL || scope == NULL) {
        return;
    }
    size_t n = 0;
    for (size_t i = 0; i < scope->items.count; i++) {
        const velo_ast_node_t *imp = scope->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag ||
            (mod >= 0 && imp->mod_id != (uint16_t)mod)) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen);
        if (velo_ast_module_path_head(q, qlen) > 0) {
            n++;
        }
    }
    if (n == 0) {
        return;
    }
    module_path_fold_t f = {.q = (const char **)malloc(n * sizeof(*f.q)),
                            .qlen = (uint32_t *)malloc(n * sizeof(*f.qlen)),
                            .n = 0};
    if (f.q == NULL || f.qlen == NULL) {
        velo_text_puts("velo: out of memory (module path fold)\n", stderr);
        abort();
    }
    for (size_t i = 0; i < scope->items.count; i++) {
        const velo_ast_node_t *imp = scope->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag ||
            (mod >= 0 && imp->mod_id != (uint16_t)mod)) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen);
        if (f.n < n && velo_ast_module_path_head(q, qlen) > 0) {
            f.q[f.n] = q;
            f.qlen[f.n] = qlen;
            f.n++;
        }
    }
    (void)velo_ast_visit_slots_ex(
        root, VELO_AST_VISIT_RESULT_TYPE | VELO_AST_VISIT_METAS,
        fold_module_path_visit, &f);
    free((void *)f.q);
    free(f.qlen);
}

/* The qualifiers of the dotted `import time` in scope; a fifth alias is not
 * lowered, so its calls run the module's task (the same park). @c self: the
 * walk is over the `time` module's own `task sleep` body. */
typedef struct {
    const char *q[4];
    uint32_t qlen[4];
    size_t n;
    bool self;
} time_sleep_lower_t;

/* In the `time` module's `task sleep`: its statement `sleep(duration)`
 * becomes the park. */
static velo_ast_visit_t
lower_own_sleep(velo_ast_node_t *n)
{
    velo_ast_node_t *call = n->a;
    if (n->kind != VELO_AST_EXPR_STMT || n->flag || call == NULL ||
        call->kind != VELO_AST_CALL || call->items.count != 1 ||
        call->a == NULL || call->a->kind != VELO_AST_IDENT ||
        call->a->text_len != 5 || memcmp(call->a->text, "sleep", 5) != 0 ||
        call->items.items[0]->kind != VELO_AST_IDENT ||
        call->items.items[0]->text_len != 8 ||
        memcmp(call->items.items[0]->text, "duration", 8) != 0) {
        return VELO_AST_VISIT_DESCEND;
    }
    velo_ast_node_t *d = call->items.items[0];
    call->items.items[0] = NULL;
    call->items.count = 0;
    velo_ast_free(call);
    n->kind = VELO_AST_SLEEP;
    n->a = d;
    return VELO_AST_VISIT_DESCEND;
}

/* The duration of @p call when it is `<q>.sleep(<d>)` or
 * `<q>.sleep(duration=<d>)` for a qualifier in @p t, else NULL. */
static velo_ast_node_t **
time_sleep_duration(const time_sleep_lower_t *t, velo_ast_node_t *call,
                    const char **q, uint32_t *qlen)
{
    const velo_ast_node_t *callee = call->a;
    if (call->kind != VELO_AST_CALL || call->items.count != 1 ||
        callee == NULL || callee->kind != VELO_AST_ATTR ||
        callee->text_len != 5 || memcmp(callee->text, "sleep", 5) != 0 ||
        callee->a == NULL || callee->a->kind != VELO_AST_IDENT) {
        return NULL;
    }
    velo_ast_node_t **arg = &call->items.items[0];
    if ((*arg)->kind == VELO_AST_KWARG) {
        if ((*arg)->text_len != 8 || memcmp((*arg)->text, "duration", 8) != 0 ||
            (*arg)->a == NULL) {
            return NULL;
        }
        arg = &(*arg)->a;
    } else if ((*arg)->kind == VELO_AST_UNARY &&
               ((*arg)->op == VELO_TOK_STAR ||
                (*arg)->op == VELO_TOK_STARSTAR)) {
        return NULL; /* a spread: the call's own diagnostics apply */
    }
    for (size_t k = 0; k < t->n; k++) {
        if (callee->a->text_len == t->qlen[k] &&
            memcmp(callee->a->text, t->q[k], t->qlen[k]) == 0) {
            *q = t->q[k];
            *qlen = t->qlen[k];
            return arg;
        }
    }
    return NULL;
}

static velo_ast_visit_t
lower_time_sleep_visit(velo_ast_node_t **slot, void *ctx)
{
    const time_sleep_lower_t *t = ctx;
    velo_ast_node_t *n = *slot;
    if (t->self) {
        return lower_own_sleep(n);
    }
    if (n->kind == VELO_AST_IMPORT) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind != VELO_AST_EXPR_STMT || n->flag || n->a == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    const char *q = NULL;
    uint32_t qlen = 0;
    velo_ast_node_t **arg = time_sleep_duration(t, n->a, &q, &qlen);
    if (arg == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    velo_ast_node_t *d = *arg;
    *arg = NULL;
    /* the park stands at the qualifier, where `time.sleep(d)` has its keyword
     * (the statement's own position is the call's, past the qualifier) */
    n->line = n->a->a->a->line;
    n->col = n->a->a->a->col;
    velo_ast_free(n->a);
    n->kind = VELO_AST_SLEEP;
    n->a = d;
    n->text = q;
    n->text_len = qlen;
    return VELO_AST_VISIT_DESCEND;
}

void
velo_ast_lower_time_sleep(velo_ast_node_t **root, const velo_ast_node_t *scope,
                          int mod)
{
    if (root == NULL || *root == NULL || scope == NULL) {
        return;
    }
    time_sleep_lower_t t = {.n = 0};
    for (size_t i = 0; i < scope->items.count; i++) {
        const velo_ast_node_t *imp = scope->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag ||
            (mod >= 0 && imp->mod_id != (uint16_t)mod) || imp->text_len != 4 ||
            memcmp(imp->text, "time", 4) != 0 ||
            t.n == sizeof t.q / sizeof t.q[0]) {
            continue;
        }
        velo_ast_import_qualifier(imp, &t.q[t.n], &t.qlen[t.n]);
        t.n++;
    }
    if (t.n > 0) {
        (void)velo_ast_visit_slots_ex(root, VELO_AST_VISIT_METAS,
                                      lower_time_sleep_visit, &t);
    }
}

void
velo_ast_lower_own_sleep(velo_ast_node_t *program)
{
    time_sleep_lower_t t = {.n = 0, .self = true};
    for (size_t i = 0; program != NULL && i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->text_len == 5 &&
            memcmp(d->text, "sleep", 5) == 0 && d->b != NULL) {
            (void)velo_ast_visit_slots_ex(&d->b, 0, lower_time_sleep_visit, &t);
        }
    }
}

bool
velo_ast_path_is_test_module(const char *name, size_t len)
{
    static const char k_ext[] = ".velo";
    static const char k_suffix[] = "_test";
    const size_t ext = sizeof k_ext - 1;
    const size_t suf = sizeof k_suffix - 1;
    if (name == NULL) {
        return false;
    }
    if (len > ext && memcmp(name + len - ext, k_ext, ext) == 0) {
        len -= ext;
    }
    return len > suf && memcmp(name + len - suf, k_suffix, suf) == 0;
}

bool
velo_ast_path_is_test_of(const char *test_path, const char *of_path)
{
    static const char k_ext[] = ".velo";
    static const char k_tail[] = "_test.velo";
    const size_t ext = sizeof k_ext - 1;
    if (test_path == NULL || of_path == NULL) {
        return false;
    }
    size_t n = strlen(of_path);
    return n > ext && memcmp(of_path + n - ext, k_ext, ext) == 0 &&
           strlen(test_path) == n - ext + sizeof k_tail - 1 &&
           memcmp(test_path, of_path, n - ext) == 0 &&
           strcmp(test_path + n - ext, k_tail) == 0;
}

bool
velo_ast_private_reaches(const velo_ast_node_t *program, uint16_t of,
                         uint16_t from)
{
    if (program == NULL || !(program->test_runner || program->test_siblings)) {
        return false;
    }
    if (from == 0 && program->test_runner) {
        return true;
    }
    return of < program->nmod_paths && from < program->nmod_paths &&
           velo_ast_path_is_test_of(program->mod_paths[from],
                                    program->mod_paths[of]);
}
