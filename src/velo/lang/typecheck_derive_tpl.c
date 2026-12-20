/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_tpl.c
 * @brief Checker: the source template of a format derive and the call-site
 *        rewrite of its front doors (seam: typecheck_derive_tpl.h).
 */

#include "velo/lang/typecheck_derive_tpl.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/ast_visit.h"
#include "velo/lang/lexer.h"
#include "velo/lang/meta.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h"

void
dtpl_put(dtpl_t *j, const char *fmt, ...)
{
    if (j->oom) {
        return;
    }
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(j->buf + j->len, j->cap - j->len, fmt, ap);
        va_end(ap);
        if (n < 0) {
            j->oom = true;
            return;
        }
        if ((size_t)n < j->cap - j->len) {
            j->len += (size_t)n;
            return;
        }
        size_t ncap = (j->cap + (size_t)n + 1) * 2;
        char *g = realloc(j->buf, ncap);
        if (g == NULL) {
            j->oom = true;
            return;
        }
        j->buf = g;
        j->cap = ncap;
    }
}

void
dtpl_indent(dtpl_t *j, int depth)
{
    for (int i = 0; i < depth; i++) {
        dtpl_put(j, "    ");
    }
}

char *
dtpl_field_expr(dtpl_t *j, const char *recv, const velo_ast_node_t *f)
{
    size_t n = strlen(recv) + 1 + f->text_len + 1;
    char *e = malloc(n);
    if (e == NULL) {
        j->oom = true;
        return NULL;
    }
    (void)snprintf(e, n, "%s.%.*s", recv, (int)f->text_len, f->text);
    return e;
}

int
dtpl_ph(dtpl_t *j, const char *minted)
{
    if (minted == NULL) {
        j->oom = true;
        return -1;
    }
    for (int i = 0; i < j->nph; i++) {
        if (strcmp(j->ph[i], minted) == 0) {
            return i;
        }
    }
    if (j->nph < 0 || j->nph > j->cap_ph) {
        j->oom = true; /* unreachable: nph only grows, within cap_ph */
        return -1;
    }
    if (j->nph == j->cap_ph) {
        int cap = j->cap_ph == 0 ? 16 : j->cap_ph * 2;
        const char **g =
            (const char **)realloc((void *)j->ph, (size_t)cap * sizeof *g);
        if (g == NULL) {
            j->oom = true;
            return -1;
        }
        j->ph = g;
        j->cap_ph = cap;
    }
    j->ph[j->nph] = minted;
    return j->nph++;
}

bool
dtpl_derives(const velo_ast_node_t *d, uint32_t mask)
{
    uint32_t have = 0;
    if (d == NULL) {
        return false;
    }
    velo_error_code_t rc = VELO_ERROR_INVALID_ARGUMENT;
    if (d->kind == VELO_AST_STRUCT_DECL && !d->flag) {
        rc = velo_lang_meta_derives(d, &have, NULL);
    } else if (d->kind == VELO_AST_ENUM_DECL) {
        rc = velo_lang_meta_enum_derives(d, &have, NULL);
    } else if (d->kind == VELO_AST_SUM_DECL) {
        rc = velo_lang_meta_sum_derives(d, &have, NULL);
    }
    return rc == VELO_SUCCESS && (have & mask) != 0;
}

void
dtpl_type(dtpl_t *j, const velo_ast_node_t *ann)
{
    if (ann->kind == VELO_AST_OPTIONAL_TYPE) {
        dtpl_type(j, ann->a);
        dtpl_put(j, " | None");
        return;
    }
    if (ann->a != NULL) {
        dtpl_put(j, "%.*s.", (int)ann->a->text_len, ann->a->text);
    }
    dtpl_put(j, "%.*s", (int)ann->text_len, ann->text);
    if (ann->items.count > 0) {
        dtpl_put(j, "[");
        for (size_t i = 0; i < ann->items.count; i++) {
            dtpl_put(j, i == 0 ? "" : ", ");
            dtpl_type(j, ann->items.items[i]);
        }
        dtpl_put(j, "]");
    }
}

bool
dtpl_module_qualifier(const tc_t *tc, uint16_t mod, const char *module,
                      const char **q, uint32_t *qlen)
{
    const size_t mlen = strlen(module);
    for (size_t i = 0; i < tc->program->items.count; i++) {
        const velo_ast_node_t *imp = tc->program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && imp->flag && imp->mod_id == mod &&
            imp->text_len == mlen && memcmp(imp->text, module, mlen) == 0) {
            velo_ast_import_qualifier(imp, q, qlen);
            return true;
        }
    }
    return false;
}

int
dtpl_expr(dtpl_t *j, const velo_ast_node_t *e)
{
    if (j->nex == j->cap_ex) {
        int cap = j->cap_ex == 0 ? 8 : j->cap_ex * 2;
        const velo_ast_node_t **g = (const velo_ast_node_t **)realloc(
            (void *)j->ex, (size_t)cap * sizeof *g);
        if (g == NULL) {
            j->oom = true;
            return -1;
        }
        j->ex = g;
        j->cap_ex = cap;
    }
    j->ex[j->nex] = e;
    return j->nex++;
}

/* ---- the graft ----------------------------------------------------------- */

typedef struct {
    const dtpl_t *j;
    bool bad;
    velo_ast_node_t *stmt; /* the latest let/assign/return/... visited */
} dtpl_patch_t;

/* No template holds this many placeholders; a larger index is malformed. */
#define DTPL_MAX_INDEX 1000000

/* The index a placeholder's digits spell after its prefix, or -1 when they
 * spell none (or one past DTPL_MAX_INDEX). */
static int
dtpl_ph_index(const velo_ast_node_t *n, uint32_t prefix_len)
{
    int idx = 0;
    for (uint32_t k = prefix_len; k < n->text_len; k++) {
        char c = n->text[k];
        if (c < '0' || c > '9' || idx > DTPL_MAX_INDEX) {
            return -1;
        }
        idx = idx * 10 + (c - '0');
    }
    return idx;
}

/* Replace each placeholder name by its minted lexeme, and each expression
 * placeholder by a clone of its expression. */
static velo_ast_visit_t
dtpl_patch_visit(velo_ast_node_t **slot, void *ctx)
{
    dtpl_patch_t *p = ctx;
    velo_ast_node_t *n = *slot;
    switch (n->kind) {
    case VELO_AST_LET:
    case VELO_AST_ASSIGN:
    case VELO_AST_RETURN:
    case VELO_AST_YIELD:
    case VELO_AST_FOR:
    case VELO_AST_IF:
    case VELO_AST_WHILE:
    case VELO_AST_MATCH:
    case VELO_AST_EXPR_STMT:
        p->stmt = n;
        break;
    default:
        break;
    }
    if (n->kind == VELO_AST_IDENT && n->text != NULL &&
        n->text_len > DTPL_EX_LEN &&
        memcmp(n->text, DTPL_EX, DTPL_EX_LEN) == 0) {
        int idx = dtpl_ph_index(n, DTPL_EX_LEN);
        velo_ast_node_t *e =
            idx >= 0 && idx < p->j->nex ? velo_ast_clone(p->j->ex[idx]) : NULL;
        if (e == NULL) {
            p->bad = true;
            return VELO_AST_VISIT_STOP;
        }
        velo_ast_free(n);
        *slot = e;
        /* The statement holding the user's expression stands where that
         * expression does, so a fault in it reports the user's line. */
        if (p->stmt != NULL && e->line != 0) {
            p->stmt->line = e->line;
            p->stmt->col = e->col;
        }
        return VELO_AST_VISIT_SKIP;
    }
    if (n->text != NULL && n->text_len > DTPL_PH_LEN &&
        memcmp(n->text, DTPL_PH, DTPL_PH_LEN) == 0 &&
        (n->kind == VELO_AST_IDENT || n->kind == VELO_AST_TASK_DECL)) {
        int idx = dtpl_ph_index(n, DTPL_PH_LEN);
        if (idx < 0 || idx >= p->j->nph) {
            p->bad = true;
            return VELO_AST_VISIT_STOP;
        }
        n->text = p->j->ph[idx];
        n->text_len = (uint32_t)strlen(p->j->ph[idx]);
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Hand @p toks to the PROGRAM, which the parsed nodes borrow from. */
static bool
dtpl_own_tokens(velo_ast_node_t *prog, velo_token_list_t *toks)
{
    velo_token_list_t *g =
        realloc(prog->aux_tokens, (prog->naux_tokens + 1) * sizeof *g);
    if (g == NULL) {
        return false;
    }
    prog->aux_tokens = g;
    prog->aux_tokens[prog->naux_tokens++] = *toks;
    return true;
}

/* Ready a parsed declaration: the struct's position and module, the minted
 * names and cloned expressions, the derived mark. */
static bool
dtpl_ready(const dtpl_t *j, velo_ast_node_t *decl)
{
    /* Positions first, so an expression placeholder's clone keeps its own
     * on its nodes and the statement holding it takes that position (see
     * dtpl_patch_visit); every other node stands at the type. */
    velo_ast_stamp_position(decl, j->decl->line, j->decl->col);
    dtpl_patch_t p = {j, false, NULL};
    (void)dtpl_patch_visit(&decl, &p);
    (void)velo_ast_visit_slots(&decl, dtpl_patch_visit, &p);
    item_macro_set_mod_ids(decl, j->decl->mod_id);
    decl->derived = true;
    return !p.bad;
}

/* Parse the template and graft its declarations: each task onto the PROGRAM
 * (owned by its expansion pool, as every minted task is), the method into
 * the struct. */
static velo_error_code_t
dtpl_graft(dtpl_t *j)
{
    tc_t *tc = j->tc;
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    velo_token_list_t toks;
    velo_ast_node_t *snip = NULL;
    if (velo_lexer_run(j->buf, j->len, &toks) != VELO_SUCCESS) {
        velo_token_list_destroy(&toks);
        goto bad;
    }
    velo_parse_diag_t pd = {0};
    if (velo_parse(&toks, &snip, &pd) != VELO_SUCCESS || snip == NULL) {
        velo_token_list_destroy(&toks);
        goto bad;
    }
    if (!dtpl_own_tokens(prog, &toks)) {
        velo_ast_free(snip);
        velo_token_list_destroy(&toks);
        goto oom;
    }
    bool lost = false;
    for (size_t i = 0; i < snip->naux_tokens; i++) {
        if (!dtpl_own_tokens(prog, &snip->aux_tokens[i])) {
            /* Leaked, not freed: a parsed node may borrow its text. */
            lost = true;
        }
    }
    free(snip->aux_tokens);
    snip->aux_tokens = NULL;
    snip->naux_tokens = 0;
    velo_error_code_t rc = lost ? VELO_ERROR_OUT_OF_MEMORY : VELO_SUCCESS;
    for (size_t i = 0; i < snip->items.count; i++) {
        velo_ast_node_t *d = snip->items.items[i];
        if (rc != VELO_SUCCESS) {
            velo_ast_free(d);
            continue;
        }
        if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL &&
            d->b->items.count == 1) {
            velo_ast_node_t *m = d->b->items.items[0];
            d->b->items.count = 0;
            velo_ast_free(d);
            if (!dtpl_ready(j, m)) {
                velo_ast_free(m);
                rc = VELO_ERROR_LANG_TYPE;
            } else if (!derive_inject((velo_ast_node_t *)j->decl, m)) {
                velo_ast_free(m);
                rc = VELO_ERROR_OUT_OF_MEMORY;
            }
            continue;
        }
        if (d->kind != VELO_AST_TASK_DECL || !dtpl_ready(j, d)) {
            velo_ast_free(d);
            rc = VELO_ERROR_LANG_TYPE;
            continue;
        }
        if (!program_append(tc, prog, d)) {
            velo_ast_free(d);
            rc = VELO_ERROR_OUT_OF_MEMORY;
            continue;
        }
        if (velo_ast_own(prog, d)) {
            d->prog_owned = true;
        }
    }
    snip->items.count = 0;
    velo_ast_free(snip);
    if (rc == VELO_ERROR_OUT_OF_MEMORY) {
        goto oom;
    }
    if (rc != VELO_SUCCESS) {
        goto bad;
    }
    return VELO_SUCCESS;
bad:
    tc_fail(tc, VELO_ERROR_LANG_TYPE, j->decl,
            "internal error: '@derive[%s]' on '%.*s' built no valid code",
            j->derive, (int)j->decl->text_len, j->decl->text);
    return VELO_ERROR_LANG_TYPE;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, j->decl, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

bool
dtpl_begin(tc_t *tc, dtpl_t *j, const velo_ast_node_t *decl, const char *derive,
           const char *prefix)
{
    *j = (dtpl_t){.tc = tc, .decl = decl, .derive = derive};
    const size_t plen = strlen(prefix);
    if (decl->text_len >= plen && memcmp(decl->text, prefix, plen) == 0) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, decl,
                "'@derive[%s]' on '%.*s': a type name starting with '%s' "
                "would collide with the derived code's locals",
                derive, (int)decl->text_len, decl->text, prefix);
        return false;
    }
    static const char *const placeholders[] = {DTPL_PH, DTPL_EX};
    for (size_t i = 0; i < sizeof placeholders / sizeof *placeholders; i++) {
        const size_t len = strlen(placeholders[i]);
        if (decl->text_len >= len &&
            memcmp(decl->text, placeholders[i], len) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, decl,
                    "'@derive[%s]' on '%.*s': a type name starting with '%s' "
                    "would collide with the derived code's placeholders",
                    derive, (int)decl->text_len, decl->text, placeholders[i]);
            return false;
        }
    }
    if (!dtpl_module_qualifier(tc, decl->mod_id, derive, &j->mq, &j->mq_len)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "'@derive[%s]' on '%.*s' needs 'import %s' in its module",
                derive, (int)decl->text_len, decl->text, derive);
        return false;
    }
    /* A door's parameters and locals live in the minted body beside the
     * qualifier, so an alias spelled like one (or like a minted local, which
     * starts with the derive's prefix) would resolve to that name. */
    static const char *const kJson[] = {"v",   "text", "strict", "path",
                                        "tag", "djw",  "self",   NULL};
    static const char *const kToml[] = {"v",   "text", "strict",    "path",
                                        "tag", "file", "max_bytes", "self",
                                        "doc", "x",    NULL};
    static const char *const kCsv[] = {
        "x",       "xs",   "row",  "cols",   "reader", "r", "header",
        "dialect", "text", "file", "strict", "self",   NULL};
    const char *const *names = strcmp(derive, "json") == 0   ? kJson
                               : strcmp(derive, "toml") == 0 ? kToml
                               : strcmp(derive, "csv") == 0  ? kCsv
                                                             : NULL;
    bool shadows = j->mq_len >= plen && memcmp(j->mq, prefix, plen) == 0;
    for (size_t i = 0; names != NULL && names[i] != NULL && !shadows; i++) {
        shadows = strlen(names[i]) == j->mq_len &&
                  memcmp(names[i], j->mq, j->mq_len) == 0;
    }
    if (shadows) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, decl,
                "'@derive[%s]' on '%.*s': the import alias '%.*s' shadows a "
                "name the derived code uses; pick another alias",
                derive, (int)decl->text_len, decl->text, (int)j->mq_len, j->mq);
        return false;
    }
    return true;
}

velo_error_code_t
dtpl_finish(dtpl_t *j, bool minted)
{
    velo_error_code_t rc;
    if (j->oom || !minted) {
        tc_fail(j->tc, VELO_ERROR_OUT_OF_MEMORY, j->decl, "out of memory");
        rc = VELO_ERROR_OUT_OF_MEMORY;
    } else {
        rc = dtpl_graft(j);
    }
    free(j->buf);
    free((void *)j->ph);
    free((void *)j->ex);
    return rc;
}

const velo_ast_node_t *
dtpl_named_type(tc_t *tc, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return NULL;
    }
    const velo_ast_node_t *d = NULL;
    if (n->kind == VELO_AST_IDENT &&
        sym_find(tc, n->text, n->text_len) == NULL) {
        d = struct_lookup(tc, n->text, n->text_len);
        if (d == NULL) {
            d = enum_lookup(tc, n->text, n->text_len);
        }
        if (d == NULL) {
            d = sum_lookup(tc, n->text, n->text_len);
        }
        return d;
    }
    if (n->kind == VELO_AST_ATTR) {
        int mod = tc_module_base(tc, n->a);
        if (mod >= 0) {
            d = module_member_struct(tc, mod, n->text, n->text_len);
            if (d == NULL) {
                d = module_member_enum(tc, mod, n->text, n->text_len);
            }
            if (d == NULL) {
                d = module_member_sum(tc, mod, n->text, n->text_len);
            }
        }
    }
    return d;
}

type_t
dtpl_call_minted(tc_t *tc, const velo_ast_node_t *node, velo_ast_node_t *callee,
                 const velo_ast_node_t *sd, const char *minted,
                 const char *what, const char *derive, uint32_t mask)
{
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    const uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    if (sig == NULL || !dtpl_derives(sd, mask)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s needs a @derive[%s] type: '%.*s' has no "
                "'@derive[%s]'",
                what, derive, (int)sd->text_len, sd->text, derive);
        return scalar(TY_ANY);
    }
    if (sd->mod_id != tc->cur_mod &&
        velo_ast_name_is_private(sd->text, sd->text_len) &&
        !velo_ast_private_reaches(tc->program, sd->mod_id, tc->cur_mod)) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                "'%.*s' is private to its module", (int)sd->text_len, sd->text);
        return scalar(TY_ANY);
    }
    /* The type the call was written on (`J` of `J.from_json`), for the
     * compiler queries: the rewrite below detaches that base. */
    callee->named_decl = sd;
    velo_ast_node_t *old_a = callee->a;
    velo_ast_node_t *old_b = callee->b;
    callee->a = NULL;
    callee->b = NULL;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, old_a)) {
        /* the orphan leaks under OOM; the rewrite still stands */
    }
    if (!velo_ast_own((velo_ast_node_t *)tc->program, old_b)) {
        /* likewise */
    }
    for (size_t i = 0; i < callee->items.count; i++) {
        (void)velo_ast_own((velo_ast_node_t *)tc->program,
                           callee->items.items[i]);
    }
    callee->items.count = 0;
    callee->kind = VELO_AST_IDENT;
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1;
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}

bool
dtpl_is_module_member(tc_t *tc, const velo_ast_node_t *at, const char *module,
                      const char *name, uint32_t nlen)
{
    const char *q = NULL;
    uint32_t ql = 0;
    return at != NULL && at->kind == VELO_AST_ATTR && at->text_len == nlen &&
           memcmp(at->text, name, nlen) == 0 && at->a != NULL &&
           at->a->kind == VELO_AST_IDENT &&
           sym_find(tc, at->a->text, at->a->text_len) == NULL &&
           dtpl_module_qualifier(tc, tc->cur_mod, module, &q, &ql) &&
           ql == at->a->text_len && memcmp(q, at->a->text, ql) == 0;
}

void
dtpl_member_text(dtpl_t *j, const velo_ast_node_t *m)
{
    const velo_ast_node_t *lit = j->str_enum ? enum_member_string(m) : NULL;
    if (lit != NULL) {
        dtpl_put(j, "%.*s", (int)lit->text_len, lit->text);
    } else {
        dtpl_put(j, "\"%.*s\"", (int)m->text_len, m->text);
    }
}

const velo_ast_node_t *
dtpl_variant_decl(tc_t *tc, const velo_ast_node_t *sum,
                  const velo_ast_node_t *v)
{
    uint16_t saved = tc->cur_mod;
    tc->cur_mod = sum->mod_id;
    const velo_ast_node_t *d = NULL;
    if (v->a != NULL) {
        int qmod = module_lookup(tc, v->a->text, v->a->text_len);
        d = qmod < 0 ? NULL
                     : module_member_struct(tc, qmod, v->text, v->text_len);
    } else {
        d = struct_lookup(tc, v->text, v->text_len);
    }
    tc->cur_mod = saved;
    return d;
}

void
dtpl_put_variant_case(dtpl_t *j, const velo_ast_node_t *v)
{
    if (v->a != NULL) {
        dtpl_put(j, "        case %.*s.%.*s(", (int)v->a->text_len, v->a->text,
                 (int)v->text_len, v->text);
    } else {
        dtpl_put(j, "        case %.*s(", (int)v->text_len, v->text);
    }
}

const velo_ast_node_t *
dtpl_index_door(tc_t *tc, const velo_ast_node_t *callee, const char *module,
                const char *name, uint32_t nlen)
{
    if (callee->kind != VELO_AST_INDEX || callee->a == NULL ||
        callee->b == NULL || callee->items.count != 0 ||
        !dtpl_is_module_member(tc, callee->a, module, name, nlen)) {
        return NULL;
    }
    return callee->b;
}
