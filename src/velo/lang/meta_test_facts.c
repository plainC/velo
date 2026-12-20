/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file meta_test_facts.c
 * @brief The `@test[...]` and `@facts[...]` getters of the meta layer (see
 * meta.h): the readers of a test's deadline and memory budget and the
 * `@facts` contract parser.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"
#include "velo/lang/meta.h"
#include "velo/lang/meta_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/uses.h"
#include "velo/lang/value.h"
#include "velo/types.h"

bool
velo_lang_meta_is_test(const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return false;
    }
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 4 && strncmp(m->text, "test", 4) == 0) {
            return true;
        }
    }
    return false;
}

/* The value of @p decl's `@test[<key>=...]` when it is a @p kind literal,
 * else NULL. */
static const velo_ast_node_t *
test_key_value(const velo_ast_node_t *decl, const char *key,
               velo_ast_kind_t kind)
{
    if (decl == NULL) {
        return NULL;
    }
    size_t len = strlen(key);
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len != 4 || strncmp(m->text, "test", 4) != 0) {
            continue;
        }
        for (size_t k = 0; k < m->items.count; k++) {
            const velo_ast_node_t *arg = m->items.items[k];
            if (arg->kind == VELO_AST_KWARG && arg->text_len == len &&
                strncmp(arg->text, key, len) == 0 && arg->a != NULL &&
                arg->a->kind == kind) {
                return arg->a;
            }
        }
    }
    return NULL;
}

const velo_ast_node_t *
velo_lang_meta_test_deadline(const velo_ast_node_t *decl)
{
    const velo_ast_node_t *d =
        test_key_value(decl, "deadline", VELO_AST_DURATION);
    return d != NULL ? d : test_key_value(decl, "deadline", VELO_AST_NONE);
}

const velo_ast_node_t *
velo_lang_meta_test_memory(const velo_ast_node_t *decl, bool vm)
{
    return test_key_value(decl, vm ? "memory_vm" : "memory", VELO_AST_INT);
}

/* The classes of @p v, an `@facts[uses=...]` value the surface pass admitted
 * (a name or a list of names), into @p out; false with @p diag set. */
static bool
facts_uses_value(meta_t *m, const velo_ast_node_t *v, unsigned *out)
{
    *out = 0;
    const bool list = v->kind == VELO_AST_LIST;
    const size_t n = list ? v->items.count : 1;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *name = list ? v->items.items[i] : v;
        if (name->text_len == 4 && memcmp(name->text, "none", 4) == 0) {
            if (list) {
                meta_fail(m, VELO_ERROR_LANG_TYPE, name,
                          "'@facts[uses=...]': 'none' stands alone, not in a "
                          "list");
                return false;
            }
            continue;
        }
        unsigned bit = velo_lang_uses_class_of(name->text, name->text_len);
        if (bit == 0) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, name,
                      "'@facts[uses=...]': no capability class '%.*s' (one "
                      "of none, fs, net, proc, clock, entropy, env, extern)",
                      (int)name->text_len, name->text);
            return false;
        }
        *out |= bit;
    }
    return true;
}

/* An `@facts[fails=...]` value the surface pass admitted: `none` stands
 * alone. Which names are error types is the comparison's
 * (velo_lang_facts_check): a name no error is never matched. */
static bool
facts_fails_value(meta_t *m, const velo_ast_node_t *v)
{
    if (v->kind != VELO_AST_LIST) {
        return true;
    }
    for (size_t i = 0; i < v->items.count; i++) {
        const velo_ast_node_t *name = v->items.items[i];
        if (name->text_len == 4 && memcmp(name->text, "none", 4) == 0) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, name,
                      "'@facts[fails=...]': 'none' stands alone, not in a "
                      "list");
            return false;
        }
    }
    return true;
}

velo_error_code_t
velo_lang_meta_facts(const velo_ast_node_t *task,
                     velo_lang_facts_contract_t *out,
                     velo_lang_eval_diag_t *diag)
{
    memset(out, 0, sizeof *out);
    if (task == NULL) {
        return VELO_SUCCESS;
    }
    for (size_t i = 0; i < task->metas.count; i++) {
        const velo_ast_node_t *a = task->metas.items[i];
        if (a->text_len == 5 && strncmp(a->text, "facts", 5) == 0) {
            out->at = a;
        }
    }
    if (out->at == NULL) {
        return VELO_SUCCESS;
    }
    meta_t m = {0};
    /* The surface rules first: the checker reads this before the decorator
     * pass would refuse an unknown key or a wrong literal kind. */
    (void)meta_check_facts_args(&m, out->at);
    for (size_t i = 0; !m.failed && i < out->at->items.count; i++) {
        const velo_ast_node_t *kw = out->at->items.items[i];
        if (kw->kind != VELO_AST_KWARG || kw->a == NULL) {
            continue;
        }
        if (kw->text_len == 5 && strncmp(kw->text, "parks", 5) == 0) {
            out->has_parks = true;
            if (!velo_lang_parse_int_literal(kw->a->text, kw->a->text_len,
                                             &out->parks)) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, kw->a,
                          "'@facts[parks=...]' does not fit a 64-bit int");
                break;
            }
        } else if (kw->text_len == 6 && strncmp(kw->text, "native", 6) == 0) {
            out->has_native = true;
            out->native = kw->a->flag != 0;
        } else if (kw->text_len == 7 && strncmp(kw->text, "rewinds", 7) == 0) {
            out->has_rewinds = true;
            out->rewinds = kw->a->flag != 0;
        } else if (kw->text_len == 4 && strncmp(kw->text, "uses", 4) == 0) {
            out->has_uses = true;
            if (!facts_uses_value(&m, kw->a, &out->uses)) {
                break;
            }
        } else if (kw->text_len == 5 && strncmp(kw->text, "fails", 5) == 0) {
            out->has_fails = true;
            out->fails = kw->a;
            if (!facts_fails_value(&m, kw->a)) {
                break;
            }
        }
    }
    if (!m.failed && !out->has_parks && !out->has_native && !out->has_rewinds &&
        !out->has_uses && !out->has_fails) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, out->at,
                  "'@facts' names no fact: give parks=, native=, rewinds=, "
                  "uses= or fails=");
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    return VELO_SUCCESS;
}
