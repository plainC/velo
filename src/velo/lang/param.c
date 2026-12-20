/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file param.c
 * @brief `@param` folding and the `--param` value set (see param.h).
 *
 * THE INJECTION RULE: a `--param` value never becomes source. A number or
 * bool is lexed on its own and must be exactly ONE literal token spanning the
 * whole value (after one optional `-` on a number); a str is escaped into a
 * string lexeme, lexed, and decoded back, and must come back byte-identical.
 * Only then is its lexeme put on a node, so whatever the value holds can at
 * most be a literal of the declared type.
 */

#include "velo/lang/param.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/lexer.h"
#include "velo/lang/meta.h"
#include "velo/lang/string.h"
#include "velo/lang/token.h"
#include "velo/lang/value.h"
#include "velo/types.h"

/* The four scalar types a parameter may be declared as. */
typedef enum {
    PARAM_INT,
    PARAM_FLOAT,
    PARAM_STR,
    PARAM_BOOL,
} param_type_t;

static const char *const k_param_type_names[] = {"int", "float", "str", "bool"};
/* The same, with the article a message reads it with. */
static const char *const k_param_type_phrases[] = {"an int", "a float", "a str",
                                                   "a bool"};

/* How much of a refused value a diagnostic quotes. */
#define PARAM_QUOTE_MAX 40

void
velo_lang_params_init(velo_lang_params_t *params)
{
    *params = (velo_lang_params_t){0};
}

void
velo_lang_params_destroy(velo_lang_params_t *params)
{
    if (params == NULL) {
        return;
    }
    free(params->items);
    *params = (velo_lang_params_t){0};
}

static void param_diag(velo_lang_eval_diag_t *diag, velo_error_code_t code,
                       const char *path, uint32_t line, uint32_t col,
                       const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;

static void
param_diag(velo_lang_eval_diag_t *diag, velo_error_code_t code,
           const char *path, uint32_t line, uint32_t col, const char *fmt, ...)
{
    if (diag == NULL) {
        return;
    }
    diag->error = code;
    diag->path = path;
    diag->line = line;
    diag->col = col;
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(diag->msg, sizeof(diag->msg), fmt, ap);
    va_end(ap);
}

static bool
is_ident(const char *s, size_t len)
{
    if (len == 0 || !((s[0] >= 'a' && s[0] <= 'z') ||
                      (s[0] >= 'A' && s[0] <= 'Z') || s[0] == '_')) {
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

/* The start of a refused value, fit to quote on one line: at most
 * PARAM_QUOTE_MAX bytes, any byte outside printable ASCII shown as `?` (a
 * terminal must not read a control sequence out of it), `...` when cut. */
static void
param_quote_for_diag(const char *v, char *out, size_t cap)
{
    size_t o = 0;
    size_t i = 0;
    for (; v[i] != '\0' && i < PARAM_QUOTE_MAX && o + 4 < cap; i++) {
        unsigned char c = (unsigned char)v[i];
        if (c < 0x20 || c >= 0x7f) {
            out[o++] = '?';
        } else {
            out[o++] = v[i];
        }
    }
    if (v[i] != '\0' && o + 3 < cap) {
        memcpy(out + o, "...", 3);
        o += 3;
    }
    out[o] = '\0';
}

velo_error_code_t
velo_lang_params_add(velo_lang_params_t *params, const char *arg,
                     velo_lang_eval_diag_t *diag)
{
    if (params == NULL || arg == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    const char *eq = strchr(arg, '=');
    size_t name_len = eq != NULL ? (size_t)(eq - arg) : strlen(arg);
    if (eq == NULL || !is_ident(arg, name_len)) {
        char shown[PARAM_QUOTE_MAX + 4];
        param_quote_for_diag(arg, shown, sizeof(shown));
        param_diag(diag, VELO_ERROR_INVALID_ARGUMENT, NULL, 0, 0,
                   "--param takes name=value, the name an identifier; got "
                   "'%s'",
                   shown);
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < params->count; i++) {
        if (params->items[i].name_len == name_len &&
            memcmp(params->items[i].name, arg, name_len) == 0) {
            param_diag(diag, VELO_ERROR_INVALID_ARGUMENT, NULL, 0, 0,
                       "--param %.*s is given twice", (int)name_len, arg);
            return VELO_ERROR_INVALID_ARGUMENT;
        }
    }
    if (params->count == params->cap) {
        size_t cap = params->cap == 0 ? 4 : params->cap * 2;
        velo_lang_param_t *grown = realloc(params->items, cap * sizeof(*grown));
        if (grown == NULL) {
            param_diag(diag, VELO_ERROR_OUT_OF_MEMORY, NULL, 0, 0,
                       "out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        params->items = grown;
        params->cap = cap;
    }
    params->items[params->count++] = (velo_lang_param_t){
        .name = arg, .name_len = name_len, .value = eq + 1, .used = false};
    return VELO_SUCCESS;
}

/* The declared type of a const, when it is one a parameter may have: a bare
 * `int`/`float`/`str`/`bool` annotation. A user type cannot take one of these
 * names (the checker refuses a type named like a builtin), so the spelling is
 * the type. */
static bool
param_type_of(const velo_ast_node_t *ann, param_type_t *out)
{
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->a != NULL ||
        ann->items.count != 0) {
        return false;
    }
    for (size_t i = 0;
         i < sizeof(k_param_type_names) / sizeof(k_param_type_names[0]); i++) {
        size_t n = strlen(k_param_type_names[i]);
        if (ann->text_len == n &&
            memcmp(ann->text, k_param_type_names[i], n) == 0) {
            *out = (param_type_t)i;
            return true;
        }
    }
    return false;
}

static velo_ast_kind_t
param_literal_kind(param_type_t t)
{
    switch (t) {
    case PARAM_INT:
        return VELO_AST_INT;
    case PARAM_FLOAT:
        return VELO_AST_FLOAT;
    case PARAM_STR:
        return VELO_AST_STRING;
    case PARAM_BOOL:
        break;
    }
    return VELO_AST_BOOL;
}

/* A literal ready to be written onto the `@param` node: the lexeme (number,
 * string) or the bool, and whether a number is negated. */
typedef struct {
    const char *text;
    size_t len;
    bool negative;
    bool bval;
} param_literal_t;

/* Is @p d a literal of type @p t, as the default of a parameter must be?
 * Fills @p out from it. */
static bool
param_default_literal(const velo_ast_node_t *d, param_type_t t,
                      param_literal_t *out)
{
    *out = (param_literal_t){0};
    if ((t == PARAM_INT || t == PARAM_FLOAT) && d->kind == VELO_AST_UNARY &&
        d->op == VELO_TOK_MINUS && d->a != NULL) {
        out->negative = true;
        d = d->a;
    }
    if (d->kind != param_literal_kind(t)) {
        return false;
    }
    if (t == PARAM_BOOL) {
        out->bval = d->flag;
        return true;
    }
    if (t == PARAM_STR && d->flag) {
        return false; /* an f-string is not a literal */
    }
    out->text = d->text;
    out->len = d->text_len;
    return true;
}

/* Does @p list hold exactly one token of @p kind starting at byte @p at of the
 * lexed text and running to its end, after a `-` at byte 0 when @p at is 1?
 * Trailing NEWLINEs (the lexer closes the logical line) are the only other
 * tokens allowed, and a comment is refused: the literal must be the WHOLE
 * value, nothing beside it. */
static const velo_token_t *
param_sole_token(const velo_token_list_t *list, velo_token_kind_t kind,
                 size_t at)
{
    if (list->error != VELO_SUCCESS || list->comment_count != 0) {
        return NULL;
    }
    size_t i = 0;
    if (at == 1) {
        if (list->count == 0 || list->tokens[0].kind != VELO_TOK_MINUS ||
            list->tokens[0].lexeme != list->source) {
            return NULL;
        }
        i = 1;
    }
    if (i >= list->count) {
        return NULL;
    }
    const velo_token_t *lit = &list->tokens[i];
    if (lit->kind != kind || lit->lexeme != list->source + at ||
        (size_t)lit->length != list->source_len - at) {
        return NULL;
    }
    for (size_t k = i + 1; k < list->count; k++) {
        if (list->tokens[k].kind != VELO_TOK_NEWLINE &&
            list->tokens[k].kind != VELO_TOK_EOF) {
            return NULL;
        }
    }
    return lit;
}

/* A str value as a string lexeme: quoted, with every byte that a lexeme
 * cannot hold verbatim escaped. Bytes from 0x80 up are kept as they are, as
 * a source literal keeps them. Caller frees. */
static char *
param_quote_str(const char *v, size_t *out_len)
{
    size_t n = strlen(v);
    char *q = malloc(n * 4 + 3);
    if (q == NULL) {
        return NULL;
    }
    size_t o = 0;
    q[o++] = '"';
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)v[i];
        if (c == '"' || c == '\\') {
            q[o++] = '\\';
            q[o++] = (char)c;
        } else if (c == '\n') {
            q[o++] = '\\';
            q[o++] = 'n';
        } else if (c == '\t') {
            q[o++] = '\\';
            q[o++] = 't';
        } else if (c == '\r') {
            q[o++] = '\\';
            q[o++] = 'r';
        } else if (c < 0x20 || c == 0x7f) {
            o += (size_t)snprintf(q + o, 5, "\\x%02x", c);
        } else {
            q[o++] = (char)c;
        }
    }
    q[o++] = '"';
    q[o] = '\0';
    *out_len = o;
    return q;
}

/* Turn @p value into a literal of type @p t by the injection rule (see the
 * file comment). The lexeme is interned on @p program. On a refusal @p why
 * says what the value had to be. */
static velo_error_code_t
param_value_literal(velo_ast_node_t *program, const char *value, param_type_t t,
                    param_literal_t *out, const char **why)
{
    *out = (param_literal_t){0};
    *why = NULL;
    char *quoted = NULL;
    const char *src = value;
    size_t src_len = strlen(value);
    size_t at = 0;
    velo_token_kind_t kind = VELO_TOK_INT;
    switch (t) {
    case PARAM_INT:
        kind = VELO_TOK_INT;
        *why = "one int literal (an optional '-', then e.g. 1000 or 0x10)";
        break;
    case PARAM_FLOAT:
        kind = VELO_TOK_FLOAT;
        *why = "one float literal (an optional '-', then e.g. 2.5 or 1e6)";
        break;
    case PARAM_BOOL:
        *why = "True or False";
        break;
    case PARAM_STR:
        kind = VELO_TOK_STRING;
        *why = "a str that reads back unchanged";
        quoted = param_quote_str(value, &src_len);
        if (quoted == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        src = quoted;
        break;
    }
    if ((t == PARAM_INT || t == PARAM_FLOAT) && src_len > 0 && src[0] == '-') {
        at = 1;
        out->negative = true;
    }
    velo_token_list_t list;
    velo_error_code_t lrc = velo_lexer_run(src, src_len, &list);
    if (lrc == VELO_ERROR_OUT_OF_MEMORY) {
        velo_token_list_destroy(&list);
        free(quoted);
        return lrc;
    }
    velo_error_code_t rc = VELO_ERROR_LANG_TYPE;
    const velo_token_t *lit = NULL;
    if (t == PARAM_BOOL) {
        lit = param_sole_token(&list, VELO_TOK_KW_TRUE, 0);
        out->bval = lit != NULL;
        if (lit == NULL) {
            lit = param_sole_token(&list, VELO_TOK_KW_FALSE, 0);
        }
        if (lit != NULL) {
            rc = VELO_SUCCESS;
        }
        velo_token_list_destroy(&list);
        free(quoted);
        return rc;
    }
    lit = param_sole_token(&list, kind, at);
    bool ok = lit != NULL;
    if (ok && t == PARAM_INT) {
        int64_t iv = 0;
        ok = velo_lang_parse_int_literal(lit->lexeme, lit->length, &iv);
        if (!ok) {
            *why = "one int literal that fits in an int";
        }
    } else if (ok && t == PARAM_FLOAT) {
        double fv = 0.0;
        ok = velo_lang_parse_float_literal(lit->lexeme, lit->length, &fv);
        if (!ok) {
            *why = "one float literal that fits in a float";
        }
    } else if (ok && t == PARAM_STR) {
        /* Decode the lexeme back: it must say exactly what was given. */
        char *back = NULL;
        size_t back_len = 0;
        if (!velo_lang_string_unescape(lit->lexeme, lit->length, &back,
                                       &back_len)) {
            velo_token_list_destroy(&list);
            free(quoted);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        ok = back_len == strlen(value) && memcmp(back, value, back_len) == 0;
        free(back);
    }
    if (ok) {
        out->text = velo_ast_own_text(program, lit->lexeme, lit->length);
        out->len = lit->length;
        rc = out->text != NULL ? VELO_SUCCESS : VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_token_list_destroy(&list);
    free(quoted);
    return rc;
}

/* Rewrite the `@param` node @p w in place into @p lit, a literal of type
 * @p t: a negated number becomes the UNARY `-` the parser builds for one.
 * The arguments are ORPHANED onto @p program, as every meta expansion's are. */
static velo_error_code_t
param_rewrite(velo_ast_node_t *program, velo_ast_node_t *w, param_type_t t,
              const param_literal_t *lit)
{
    velo_ast_node_t *num = NULL;
    if (lit->negative) {
        num = calloc(1, sizeof(*num));
        if (num == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        num->kind = param_literal_kind(t);
        num->line = w->line;
        num->col = w->col;
        num->aux = -1;
        num->mod_id = w->mod_id;
        num->text = lit->text;
        num->text_len = (uint32_t)lit->len;
    }
    for (size_t i = 0; i < w->items.count; i++) {
        if (!velo_ast_own(program, w->items.items[i])) {
            free(num);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        w->items.items[i] = NULL;
    }
    free((void *)w->items.items);
    w->items = (velo_ast_list_t){0};
    w->flag = false; /* was the META's form bit */
    if (num != NULL) {
        w->kind = VELO_AST_UNARY;
        w->op = VELO_TOK_MINUS;
        w->a = num;
        w->text = NULL;
        w->text_len = 0;
    } else if (t == PARAM_BOOL) {
        w->kind = VELO_AST_BOOL;
        w->text = NULL;
        w->text_len = 0;
        w->flag = lit->bval;
    } else {
        w->kind = param_literal_kind(t);
        w->text = lit->text;
        w->text_len = (uint32_t)lit->len;
    }
    return VELO_SUCCESS;
}

/* Is @p e an `@param(...)` invocation? Only the name is asked: whether it is
 * WELL-formed is velo_lang_meta_expr's, after this says it is ours. */
static bool
is_param_meta(const velo_ast_node_t *e)
{
    return e != NULL && e->kind == VELO_AST_META && e->text_len == 5 &&
           memcmp(e->text, "param", 5) == 0;
}

/* One folded parameter's name and where it was declared, for the
 * declared-twice check. */
typedef struct {
    const char *name;
    uint32_t len;
    uint32_t line;
} param_seen_t;

static const char *
param_mod_path(const velo_ast_node_t *program, uint16_t mod_id)
{
    if (program->mod_paths != NULL && mod_id < program->nmod_paths) {
        return program->mod_paths[mod_id];
    }
    return NULL;
}

/* Fold the `@param` that is @p cd's whole value. @p seen collects the names
 * folded so far (capacity: one per declaration). */
static velo_error_code_t
param_fold_const(velo_ast_node_t *program, velo_ast_node_t *cd,
                 velo_lang_params_t *params, param_seen_t *seen, size_t *nseen,
                 velo_lang_eval_diag_t *diag)
{
    velo_ast_node_t *w = cd->b;
    const char *path = param_mod_path(program, cd->mod_id);
    velo_lang_meta_expr_t got;
    velo_lang_eval_diag_t d = {0};
    if (!velo_lang_meta_expr(w, &got, &d) || got != VELO_LANG_META_EXPR_PARAM) {
        velo_error_code_t code =
            d.error != VELO_SUCCESS ? d.error : VELO_ERROR_LANG_TYPE;
        param_diag(diag, code, path, d.line != 0 ? d.line : w->line,
                   d.line != 0 ? d.col : w->col, "%s", d.msg);
        return code;
    }
    const velo_ast_node_t *name = w->items.items[0];
    if (name->kind != VELO_AST_STRING || name->flag || name->text_len < 2 ||
        name->text[0] != '"' || name->text[name->text_len - 1] != '"' ||
        !is_ident(name->text + 1, name->text_len - 2)) {
        param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                   "'@param' takes the parameter's name first, as a string "
                   "literal holding an identifier: "
                   "'const %.*s: int = @param(\"%.*s\", 1000)'",
                   (int)cd->text_len, cd->text, (int)cd->text_len, cd->text);
        return VELO_ERROR_LANG_TYPE;
    }
    const char *pname = name->text + 1;
    uint32_t plen = name->text_len - 2;
    if (cd->mod_id != 0) {
        param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                   "'@param(\"%.*s\")' stands only in the program's main "
                   "module: --param sets the program, and an imported "
                   "module's constants are its own",
                   (int)plen, pname);
        return VELO_ERROR_LANG_TYPE;
    }
    param_type_t t = PARAM_INT;
    if (!param_type_of(cd->a, &t)) {
        param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                   "'@param(\"%.*s\")': const '%.*s' must be declared int, "
                   "float, str or bool",
                   (int)plen, pname, (int)cd->text_len, cd->text);
        return VELO_ERROR_LANG_TYPE;
    }
    for (size_t i = 0; i < *nseen; i++) {
        if (seen[i].len == plen && memcmp(seen[i].name, pname, plen) == 0) {
            param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                       "'@param(\"%.*s\")' is declared twice (first on line "
                       "%u)",
                       (int)plen, pname, seen[i].line);
            return VELO_ERROR_LANG_TYPE;
        }
    }
    seen[(*nseen)++] = (param_seen_t){pname, plen, w->line};

    param_literal_t lit;
    if (w->items.count > 1 &&
        !param_default_literal(w->items.items[1], t, &lit)) {
        param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                   "'@param(\"%.*s\")': the default must be %s literal, the "
                   "type const '%.*s' declares",
                   (int)plen, pname, k_param_type_phrases[t], (int)cd->text_len,
                   cd->text);
        return VELO_ERROR_LANG_TYPE;
    }
    velo_lang_param_t *given = NULL;
    for (size_t i = 0; params != NULL && i < params->count; i++) {
        if (params->items[i].name_len == plen &&
            memcmp(params->items[i].name, pname, plen) == 0) {
            given = &params->items[i];
            break;
        }
    }
    if (given != NULL) {
        given->used = true;
        const char *why = NULL;
        velo_error_code_t vrc =
            param_value_literal(program, given->value, t, &lit, &why);
        if (vrc == VELO_ERROR_OUT_OF_MEMORY) {
            param_diag(diag, vrc, path, w->line, w->col, "out of memory");
            return vrc;
        }
        if (vrc != VELO_SUCCESS) {
            char shown[PARAM_QUOTE_MAX + 4];
            param_quote_for_diag(given->value, shown, sizeof(shown));
            param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                       "--param %.*s=%s: '@param(\"%.*s\")' is declared %s, "
                       "so the value must be %s",
                       (int)plen, pname, shown, (int)plen, pname,
                       k_param_type_names[t], why);
            return VELO_ERROR_LANG_TYPE;
        }
    } else if (w->items.count < 2) {
        param_diag(diag, VELO_ERROR_LANG_TYPE, path, w->line, w->col,
                   "'@param(\"%.*s\")' has no default, so it needs "
                   "'--param %.*s=<%s>'",
                   (int)plen, pname, (int)plen, pname, k_param_type_names[t]);
        return VELO_ERROR_LANG_TYPE;
    }
    velo_error_code_t rc = param_rewrite(program, w, t, &lit);
    if (rc != VELO_SUCCESS) {
        param_diag(diag, rc, path, w->line, w->col, "out of memory");
    }
    return rc;
}

velo_error_code_t
velo_lang_params_apply(velo_ast_node_t *program, velo_lang_params_t *params,
                       velo_lang_eval_diag_t *diag)
{
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    size_t nconst = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *cd = program->items.items[i];
        if (cd->kind == VELO_AST_CONST_DECL && is_param_meta(cd->b)) {
            nconst++;
        }
    }
    /* One slot past the count, so the array exists even when it is 0. */
    param_seen_t *seen = malloc((nconst + 1) * sizeof(*seen));
    if (seen == NULL) {
        param_diag(diag, VELO_ERROR_OUT_OF_MEMORY, NULL, 0, 0, "out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    size_t nseen = 0;
    velo_error_code_t rc = VELO_SUCCESS;
    for (size_t i = 0; i < program->items.count && rc == VELO_SUCCESS; i++) {
        velo_ast_node_t *cd = program->items.items[i];
        if (cd->kind == VELO_AST_CONST_DECL && is_param_meta(cd->b)) {
            rc = param_fold_const(program, cd, params, seen, &nseen, diag);
        }
    }
    free(seen);
    for (size_t i = 0;
         rc == VELO_SUCCESS && params != NULL && i < params->count; i++) {
        if (!params->items[i].used) {
            param_diag(diag, VELO_ERROR_LANG_TYPE, NULL, 0, 0,
                       "--param %.*s: the program declares no "
                       "'@param(\"%.*s\")'",
                       (int)params->items[i].name_len, params->items[i].name,
                       (int)params->items[i].name_len, params->items[i].name);
            rc = VELO_ERROR_LANG_TYPE;
        }
    }
    return rc;
}
