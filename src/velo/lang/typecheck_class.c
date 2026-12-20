/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_class.c
 * @brief Checker: a struct method's decorators. `@property` makes a method
 *        taking only `self` a read-only computed field: `s.area` is
 *        rewritten into the call `s.area()`. `@staticmethod` makes a method
 *        with no `self` a task of the type: it is hoisted out of the struct
 *        into the minted task `<Struct>___I___st_<name><mod>`, and
 *        `P.make(...)` is rewritten into a call of it. Neither backend learns
 *        either decorator exists.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/meta.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

bool
method_is_property(const velo_ast_node_t *m)
{
    for (size_t i = 0; m != NULL && i < m->metas.count; i++) {
        if (name_eq(m->metas.items[i], "property")) {
            return true;
        }
    }
    return false;
}

/* Does @p text hold `__` anywhere (a minted name's joint is built of it)? */
static bool
name_has_dunder_run(const char *text, uint32_t len)
{
    for (uint32_t i = 0; i + 1 < len; i++) {
        if (text[i] == '_' && text[i + 1] == '_') {
            return true;
        }
    }
    return false;
}

/* Another method or a field of @p sdecl spelled like its method @p m. */
static bool
name_taken_beside(const velo_ast_node_t *sdecl, const velo_ast_node_t *m)
{
    if (field_index(sdecl, m->text, m->text_len) >= 0) {
        return true;
    }
    for (size_t i = 0; i < sdecl->b->items.count; i++) {
        const velo_ast_node_t *o = sdecl->b->items.items[i];
        if (o != m && o->text_len == m->text_len &&
            memcmp(o->text, m->text, m->text_len) == 0) {
            return true;
        }
    }
    return false;
}

void
check_struct_method_attrs(tc_t *tc, const velo_ast_node_t *sdecl)
{
    if (sdecl->b == NULL) {
        return;
    }
    /* What `@derive` mints on the type is a member a static method of the
     * same name would shadow. Read quietly: the decorator pass reports a
     * malformed list. */
    uint32_t derives = 0;
    (void)velo_lang_meta_derives(sdecl, &derives, NULL);
    for (size_t i = 0; i < sdecl->b->items.count && !tc->failed; i++) {
        const velo_ast_node_t *m = sdecl->b->items.items[i];
        uint32_t mask = 0;
        velo_lang_eval_diag_t d = {0};
        if (velo_lang_meta_method_attrs(m, &mask, &d) != VELO_SUCCESS) {
            tc_fail(tc, d.error, m, "%s", d.msg);
            return;
        }
        if ((mask & VELO_LANG_META_METHOD_STATIC) != 0) {
            if ((mask & VELO_LANG_META_METHOD_PROPERTY) != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                        "'%.*s' cannot be both '@property' and "
                        "'@staticmethod'",
                        (int)m->text_len, m->text);
                return;
            }
            if (velo_ast_decl_is_generic(sdecl)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                        "'@staticmethod' '%.*s' of generic struct '%.*s' is "
                        "not supported: make it a task",
                        (int)m->text_len, m->text, (int)sdecl->text_len,
                        sdecl->text);
                return;
            }
            if (name_taken_beside(sdecl, m) ||
                ((derives & VELO_LANG_META_DERIVE_JSON) != 0 &&
                 (name_eq(m, "from_json") || name_eq(m, "to_json"))) ||
                ((derives & VELO_LANG_META_DERIVE_TOML) != 0 &&
                 name_eq(m, "from_toml")) ||
                ((derives & VELO_LANG_META_DERIVE_CSV) != 0 &&
                 name_eq(m, "from_csv"))) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                        "'%.*s' is both a '@staticmethod' and another member "
                        "of '%.*s'; rename one",
                        (int)m->text_len, m->text, (int)sdecl->text_len,
                        sdecl->text);
                return;
            }
            if (name_has_dunder_run(m->text, m->text_len)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                        "'@staticmethod' '%.*s': a static method's name "
                        "holds no '__'",
                        (int)m->text_len, m->text);
                return;
            }
            continue;
        }
        if ((mask & VELO_LANG_META_METHOD_PROPERTY) == 0) {
            continue;
        }
        if (m->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "'@property' method '%.*s' takes only self",
                    (int)m->text_len, m->text);
            return;
        }
        if (field_index(sdecl, m->text, m->text_len) >= 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "'%.*s' is both a field and a '@property' of '%.*s'; "
                    "rename one",
                    (int)m->text_len, m->text, (int)sdecl->text_len,
                    sdecl->text);
            return;
        }
    }
}

type_t
check_property_read(tc_t *tc, velo_ast_node_t *node, type_t base)
{
    velo_ast_node_t *attr =
        derive_named(VELO_AST_ATTR, node, node->text, node->text_len);
    if (attr == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    attr->a = node->a;
    attr->derived = true; /* the checker wrote the call: not a refused one */
    if (tc->quiet) {
        /* A provisional check must not rewrite: ask a detached call. */
        velo_ast_node_t *call = derive_node(VELO_AST_CALL, node);
        if (call == NULL) {
            attr->a = NULL;
            velo_ast_free(attr);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return scalar(TY_ANY);
        }
        call->aux = -1;
        call->a = attr;
        /* Typed already: never walked again; the arming dies here. */
        const size_t mark = tc->narmed;
        tc_arm_checked_arg(tc, attr->a, base);
        type_t ret = check_call(tc, call);
        tc->narmed = mark;
        attr->a = NULL; /* the base stays the ATTR's */
        velo_ast_free(call);
        return ret;
    }
    node->kind = VELO_AST_CALL;
    node->op = 0;
    node->aux = -1;
    node->a = attr;
    node->text = NULL;
    node->text_len = 0;
    node->items.count = 0;
    /* The receiver is typed already: check_call reads it armed, so a
     * property chain stays linear. Checked through check_call directly:
     * stamp the type here, as build_dunder_call does. */
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, attr->a, base);
    type_t ret = check_call(tc, node);
    tc->narmed = mark;
    record_node_type(tc, node, ret);
    return ret;
}

/* Is @p m a `@staticmethod`? */
static bool
method_is_static(const velo_ast_node_t *m)
{
    for (size_t i = 0; m != NULL && i < m->metas.count; i++) {
        if (name_eq(m->metas.items[i], "staticmethod")) {
            return true;
        }
    }
    return false;
}

const char *
static_method_lex(tc_t *tc, const velo_ast_node_t *sdecl, const char *name,
                  uint32_t len)
{
    char *role = malloc((size_t)len + 4);
    if (role == NULL) {
        return NULL;
    }
    /* `st_` opens no other derived_task_lex role, so the minted name is
     * unique among a struct's derived tasks. */
    memcpy(role, "st_", 3);
    memcpy(role + 3, name, len);
    role[len + 3] = '\0';
    const char *lex = derived_task_lex(tc, sdecl, role);
    free(role);
    return lex;
}

const char *
tc_dotted_shown(tc_t *tc, const velo_ast_node_t *decl, const char *name,
                uint32_t len)
{
    size_t n = (size_t)decl->text_len + 1 + len;
    char *buf = malloc(n);
    if (buf == NULL) {
        return NULL;
    }
    memcpy(buf, decl->text, decl->text_len);
    buf[decl->text_len] = '.';
    memcpy(buf + decl->text_len + 1, name, len);
    const char *own = velo_ast_own_text((velo_ast_node_t *)tc->program, buf, n);
    free(buf);
    return own;
}

bool
task_is_static_method(const velo_ast_node_t *t)
{
    return t != NULL && t->static_of != NULL;
}

/* Drop @p m's `@staticmethod` (a task's decorators are a task's, and this one
 * names a method position). */
static void
strip_static_meta(velo_ast_node_t *m)
{
    size_t k = 0;
    for (size_t i = 0; i < m->metas.count; i++) {
        velo_ast_node_t *meta = m->metas.items[i];
        if (name_eq(meta, "staticmethod")) {
            velo_ast_free(meta);
        } else {
            m->metas.items[k++] = meta;
        }
    }
    m->metas.count = k;
}

void
hoist_static_methods(tc_t *tc, velo_ast_node_t *sdecl)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    if (sdecl->b == NULL) {
        return;
    }
    size_t k = 0;
    for (size_t i = 0; i < sdecl->b->items.count; i++) {
        velo_ast_node_t *m = sdecl->b->items.items[i];
        if (tc->failed || !method_is_static(m)) {
            sdecl->b->items.items[k++] = m;
            continue;
        }
        const char *lex = static_method_lex(tc, sdecl, m->text, m->text_len);
        if (lex == NULL || !program_append(tc, prog, m)) {
            sdecl->b->items.items[k++] = m;
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, m, "out of memory");
            continue;
        }
        strip_static_meta(m);
        /* What diagnostics and the runtime show: `P.make`, never the
         * minted name. */
        const char *shown = tc_dotted_shown(tc, sdecl, m->text, m->text_len);
        if (shown != NULL) {
            m->src_name = shown;
            m->src_name_len = (uint32_t)strlen(shown);
        }
        m->text = lex;
        m->text_len = (uint32_t)strlen(lex);
        m->derived = true; /* reachable by its flat name from any module */
        m->static_of = sdecl;
        m->mod_id = sdecl->mod_id;
        if (velo_ast_own(prog, m)) {
            m->prog_owned = true;
        }
    }
    sdecl->b->items.count = k;
}

const tc_sig_t *
static_method_target(tc_t *tc, const velo_ast_node_t *callee)
{
    const velo_ast_node_t *b = callee->a;
    const velo_ast_node_t *sd = NULL;
    if (b == NULL) {
        return NULL;
    }
    if (b->kind == VELO_AST_IDENT &&
        sym_find(tc, b->text, b->text_len) == NULL) {
        sd = struct_lookup(tc, b->text, b->text_len);
    } else if (b->kind == VELO_AST_ATTR && b->a != NULL &&
               b->a->kind == VELO_AST_IDENT &&
               sym_find(tc, b->a->text, b->a->text_len) == NULL) {
        int mmod = module_lookup(tc, b->a->text, b->a->text_len);
        if (mmod >= 0) {
            sd = module_member_struct(tc, mmod, b->text, b->text_len);
        }
    }
    if (sd == NULL) {
        return NULL;
    }
    const char *lex = static_method_lex(tc, sd, callee->text, callee->text_len);
    const tc_sig_t *sig =
        lex != NULL ? sig_lookup_any(tc, lex, (uint32_t)strlen(lex)) : NULL;
    if (sig != NULL && sd->mod_id != tc->cur_mod &&
        velo_ast_name_is_private(sd->text, sd->text_len) &&
        !velo_ast_private_reaches(tc->program, sd->mod_id, tc->cur_mod)) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, callee,
                "'%.*s' is private to its module", (int)sd->text_len, sd->text);
        return NULL;
    }
    if (sig != NULL &&
        !tc_method_reachable(tc, callee, sd, callee->text, callee->text_len)) {
        return NULL;
    }
    return sig;
}

void
tc_static_call_retarget(tc_t *tc, velo_ast_node_t *callee,
                        const velo_ast_node_t *task)
{
    callee->named_decl = task->static_of;
    (void)velo_ast_own((velo_ast_node_t *)tc->program, callee->a);
    callee->a = NULL;
    callee->kind = VELO_AST_IDENT;
    callee->text = task->text;
    callee->text_len = task->text_len;
    callee->aux = -1;
}

type_t
check_static_method_call(tc_t *tc, const velo_ast_node_t *node,
                         velo_ast_node_t *callee, const tc_sig_t *sig)
{
    /* Rewritten under a quiet check too: the rewrite is idempotent (a re-check
     * meets an ordinary call of the task). The type-name base is handed to
     * the program; under OOM the orphan leaks and the rewrite still stands.
     * The callee keeps the type it was written on (`P` of `P.make`) for the
     * compiler queries. */
    tc_static_call_retarget(tc, callee, sig->decl);
    return check_call(tc, node);
}
