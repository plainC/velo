/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_format.c
 * @brief Checker: `"...".format(args)` and `"..." % args` with a LITERAL
 *        format string.
 *
 * Both forms are rewritten in place into the concatenation an f-string
 * desugars to (`"a" + str(x) + "b" + format(y, "5.2f")`), so the holes are
 * ordinary checked expressions and neither backend learns that `.format` or
 * `%` formatting exists. Everything the f-string path cannot say (a named
 * field, `!r`, a nested spec, `%(name)s`, a flag `format` has no spelling
 * for, a non-literal format string) is refused with a hint.
 *
 * Evaluation order: the concatenation evaluates left to right, so an argument
 * used once, in field order, runs once and in the written order. An argument
 * that is not pure (a call, ...) is accepted only under that shape; with all
 * arguments pure, a repeated or reordered field just reads it again.
 *
 * Rendering order: each hole renders as the concatenation reaches it, but
 * Python evaluates every argument first. late_action_hint refuses the
 * argument lists where the two can differ: an argument that can run user
 * code after one with a non-scalar value, or one that can only fault after
 * one whose rendering can run user code.
 *
 * Each argument is typed once: the probes there type a node through
 * tc_check_arg_once, so the next check of it (the whole argument's, or the
 * concatenation's in commit) reads the armed type instead of walking it
 * again. A nesting of either form inside itself stays linear in its depth.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

/* One piece of the parsed format: a literal chunk (arg < 0) or a hole. */
typedef struct {
    char *text;    /* chunk: raw literal text; hole: the format spec */
    size_t len;    /* bytes of text */
    int arg;       /* the argument index, or -1 for a chunk */
    bool wrap_str; /* `%s`: render through str() first */
} piece_t;

typedef struct {
    piece_t *v;
    size_t n;
    size_t cap;
    char *buf; /* the chunk being accumulated */
    size_t buf_n;
    size_t buf_cap;
    bool oom;
} fmt_t;

static void
buf_put(fmt_t *f, const char *s, size_t n)
{
    if (f->buf_n + n > f->buf_cap) {
        size_t cap = f->buf_cap == 0 ? 64 : f->buf_cap * 2;
        while (cap < f->buf_n + n) {
            cap *= 2;
        }
        char *g = (char *)realloc(f->buf, cap);
        if (g == NULL) {
            f->oom = true;
            return;
        }
        f->buf = g;
        f->buf_cap = cap;
    }
    memcpy(f->buf + f->buf_n, s, n);
    f->buf_n += n;
}

static void
piece_push(fmt_t *f, const char *s, size_t n, int arg, bool wrap_str)
{
    if (f->n == f->cap) {
        size_t cap = f->cap == 0 ? 8 : f->cap * 2;
        piece_t *g = (piece_t *)realloc(f->v, cap * sizeof(piece_t));
        if (g == NULL) {
            f->oom = true;
            return;
        }
        f->v = g;
        f->cap = cap;
    }
    char *copy = (char *)malloc(n + 1);
    if (copy == NULL) {
        f->oom = true;
        return;
    }
    memcpy(copy, s, n);
    copy[n] = '\0';
    f->v[f->n++] = (piece_t){copy, n, arg, wrap_str};
}

/* Close the chunk being accumulated (kept even when empty: the caller drops
 * the empty ones). */
static void
chunk_flush(fmt_t *f)
{
    piece_push(f, f->buf != NULL ? f->buf : "", f->buf_n, -1, false);
    f->buf_n = 0;
}

static void
fmt_free(fmt_t *f)
{
    for (size_t i = 0; i < f->n; i++) {
        free(f->v[i].text);
    }
    free(f->v);
    free(f->buf);
}

/* The literal's content; false when @p s is not a plain "..." literal
 * (a raw or triple-quoted one is refused: its escapes mean something else). */
static bool
literal_body(const velo_ast_node_t *s, const char **body, size_t *blen)
{
    if (s->text == NULL || s->text_len < 2 || s->text[0] != '"') {
        return false;
    }
    if (s->text_len >= 6 && s->text[1] == '"' && s->text[2] == '"') {
        return false;
    }
    *body = s->text + 1;
    *blen = s->text_len - 2;
    return true;
}

/* An argument that can be read again, or earlier, with no observable change:
 * a name, a literal, or a field of one (an index read can fault). */
static bool
arg_is_inert(const velo_ast_node_t *e)
{
    switch (e->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BOOL:
        return true;
    case VELO_AST_ATTR:
        return arg_is_inert(e->a);
    default:
        return false;
    }
}

/* A type whose value a later expression cannot change once it is read: the
 * scalars, and a tuple of them. Everything else is reachable shared state. */
static bool
type_is_value(type_t t)
{
    switch (t.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_CHAR:
    case TY_STRING:
    case TY_NONE:
    case TY_ENUM:
        return true;
    case TY_TUPLE:
        if (t.elems == NULL) {
            return false;
        }
        for (uint32_t i = 0; i < t.nelems; i++) {
            if (t.elems[i] == NULL || !type_is_value(*t.elems[i])) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* Can rendering a value of type @p t run no user code (no `__str__`)? */
static bool
type_render_inert(type_t t)
{
    if (t.kind == TY_ENUM && method_lookup(t.sdecl, "__str__", 7) != NULL) {
        return false; /* a hand-written __str__ is user code */
    }
    if (type_is_value(t)) {
        return true;
    }
    switch (t.kind) {
    case TY_LIST:
    case TY_SET:
        return t.elem == NULL || type_render_inert(*t.elem);
    case TY_DICT:
        return (t.key == NULL || type_render_inert(*t.key)) &&
               (t.elem == NULL || type_render_inert(*t.elem));
    default:
        return false;
    }
}

/* What an argument can do when it runs. */
typedef enum {
    ACT_NONE,   /* reads names and fields, scalar arithmetic */
    ACT_FAULT,  /* may fault (an index read, `/` `//` `%` `**`), nothing else */
    ACT_EFFECT, /* may run user code: a call, a user operator, ... */
} act_t;

static act_t
act_max(act_t a, act_t b)
{
    if (a == ACT_EFFECT || b == ACT_EFFECT) {
        return ACT_EFFECT;
    }
    if (a == ACT_FAULT || b == ACT_FAULT) {
        return ACT_FAULT;
    }
    return ACT_NONE;
}

static act_t
arg_acts(tc_t *tc, const velo_ast_node_t *e)
{
    switch (e->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BOOL:
        return ACT_NONE;
    case VELO_AST_ATTR:
        return arg_acts(tc, e->a);
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT: {
        act_t r = ACT_NONE;
        for (size_t i = 0; i < e->items.count; i++) {
            r = act_max(r, arg_acts(tc, e->items.items[i]));
        }
        return r;
    }
    case VELO_AST_UNARY: {
        /* Children are classified BEFORE they are type-checked: checking
         * rewrites an operand in place (a list `+`, ...). */
        if (e->op != VELO_TOK_MINUS && e->op != VELO_TOK_KW_NOT) {
            return ACT_EFFECT;
        }
        act_t r = arg_acts(tc, e->a);
        if (r == ACT_EFFECT) {
            return r; /* the operand's type cannot change the answer */
        }
        return type_render_inert(tc_check_arg_once(tc, e->a)) ? r : ACT_EFFECT;
    }
    case VELO_AST_BINARY: {
        act_t r = ACT_NONE;
        switch (e->op) {
        case VELO_TOK_PLUS:
        case VELO_TOK_MINUS:
        case VELO_TOK_STAR:
        case VELO_TOK_EQ:
        case VELO_TOK_NE:
        case VELO_TOK_LT:
        case VELO_TOK_LE:
        case VELO_TOK_GT:
        case VELO_TOK_GE:
        case VELO_TOK_KW_AND:
        case VELO_TOK_KW_OR:
            break;
        case VELO_TOK_SLASH:
        case VELO_TOK_SLASHSLASH:
        case VELO_TOK_PERCENT:
        case VELO_TOK_STARSTAR:
            r = ACT_FAULT;
            break;
        default:
            return ACT_EFFECT;
        }
        r = act_max(r, act_max(arg_acts(tc, e->a), arg_acts(tc, e->b)));
        if (r == ACT_EFFECT) {
            return r;
        }
        if (!type_render_inert(tc_check_arg_once(tc, e->a)) ||
            !type_render_inert(tc_check_arg_once(tc, e->b))) {
            return ACT_EFFECT;
        }
        return r;
    }
    case VELO_AST_INDEX: {
        if (e->b == NULL) {
            return ACT_EFFECT;
        }
        act_t r =
            act_max(ACT_FAULT, act_max(arg_acts(tc, e->a), arg_acts(tc, e->b)));
        if (r == ACT_EFFECT) {
            return r;
        }
        return type_render_inert(tc_check_arg_once(tc, e->b)) ? r : ACT_EFFECT;
    }
    case VELO_AST_CALL: {
        /* The builtin len() over a builtin container only: a name the user
         * bound (tc_name_user_bound) or a struct's __len__ is user code. */
        if (e->a == NULL || e->a->kind != VELO_AST_IDENT || e->flag ||
            e->items.count != 1 || !name_eq(e->a, "len") ||
            tc_name_user_bound(tc, e->a->text, e->a->text_len)) {
            return ACT_EFFECT;
        }
        act_t r = arg_acts(tc, e->items.items[0]);
        if (r == ACT_EFFECT) {
            return r;
        }
        switch (tc_check_arg_once(tc, e->items.items[0]).kind) {
        case TY_LIST:
        case TY_SET:
        case TY_DICT:
        case TY_STRING:
        case TY_TUPLE:
            return r;
        default:
            return ACT_EFFECT;
        }
    }
    default:
        return ACT_EFFECT;
    }
}

/* Is @p t a tuple type with a type for each of @p n items? */
static bool
tuple_type_of_items(type_t t, size_t n)
{
    if (t.kind != TY_TUPLE || t.elems == NULL || t.nelems != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (t.elems[i] == NULL) {
            return false;
        }
    }
    return true;
}

/* Python evaluates every argument and then renders; the rewrite renders each
 * hole as the concatenation reaches it. Refused: an argument that can run
 * user code after one whose value is non-scalar (a list, struct, ... may be
 * what it changes, however the earlier one was spelled), and an argument that
 * can only fault after one whose rendering can run user code. @p typed, when
 * non-NULL, is the tuple type of the already checked @p items. Returns the
 * hint or NULL. */
static const char *
late_action_hint(tc_t *tc, velo_ast_node_t *const *items, size_t n,
                 const type_t *typed)
{
    bool shared_before = false;
    bool user_render_before = false;
    for (size_t j = 0; j < n; j++) {
        act_t act = arg_acts(tc, items[j]);
        if ((act == ACT_EFFECT && shared_before) ||
            (act == ACT_FAULT && user_render_before)) {
            /* report a problem in the rest of the arguments first */
            for (size_t k = j; k < n; k++) {
                (void)check_expr(tc, items[k]);
            }
            return "a later argument could change what an earlier one "
                   "renders (Python evaluates all arguments first): bind the "
                   "later argument to a name first";
        }
        if (j + 1 < n) {
            type_t t = typed != NULL ? *typed->elems[j]
                                     : tc_check_arg_once(tc, items[j]);
            shared_before =
                shared_before || !type_is_value(t) || !type_render_inert(t);
            user_render_before = user_render_before || !type_render_inert(t);
        }
    }
    return NULL;
}

/* ---- `"...{}...".format(args)` ---------------------------------------- */

/* Parse the brace format; false after a diagnostic. Holes are numbered into
 * piece.arg (auto numbering resolved). */
static bool
parse_braces(tc_t *tc, const velo_ast_node_t *node, const char *body,
             size_t blen, fmt_t *f)
{
    bool saw_auto = false;
    bool saw_manual = false;
    int auto_n = 0;
    size_t i = 0;
    while (i < blen) {
        char c = body[i];
        if (c == '\\' && i + 1 < blen) {
            buf_put(f, body + i, 2);
            i += 2;
        } else if (c == '{' && i + 1 < blen && body[i + 1] == '{') {
            buf_put(f, "{", 1);
            i += 2;
        } else if (c == '}' && i + 1 < blen && body[i + 1] == '}') {
            buf_put(f, "}", 1);
            i += 2;
        } else if (c == '}') {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "single '}' in a format string (write '}}' for a brace)");
            return false;
        } else if (c == '{') {
            size_t j = i + 1;
            while (j < blen && body[j] != '}' && body[j] != '{') {
                j++;
            }
            if (j >= blen) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "unterminated '{' in a format string");
                return false;
            }
            if (body[j] == '{') {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a nested '{' in a format spec is not supported "
                        "(write the width into the spec)");
                return false;
            }
            size_t k = i + 1;
            while (k < j && body[k] != ':' && body[k] != '!') {
                k++;
            }
            if (k < j && body[k] == '!') {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'!r'/'!s' conversion is not supported in format(): "
                        "use str(x) in an f-string");
                return false;
            }
            size_t nlen = k - (i + 1);
            int arg = -1;
            if (nlen == 0) {
                saw_auto = true;
                arg = auto_n++;
            } else {
                int v = 0;
                bool digits = nlen <= 6;
                for (size_t d = 0; d < nlen && digits; d++) {
                    char dc = body[i + 1 + d];
                    digits = dc >= '0' && dc <= '9';
                    v = v * 10 + (dc - '0');
                }
                if (!digits) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                            "format() supports only positional '{}' / '{N}' "
                            "fields, not '{%.*s}': use an f-string",
                            (int)nlen, body + i + 1);
                    return false;
                }
                saw_manual = true;
                arg = v;
            }
            if (saw_auto && saw_manual) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "cannot mix '{}' and '{N}' fields in one format "
                        "string");
                return false;
            }
            chunk_flush(f);
            size_t spec_at = k < j ? k + 1 : j;
            piece_push(f, body + spec_at, j - spec_at, arg, false);
            i = j + 1;
        } else {
            buf_put(f, &c, 1);
            i++;
        }
    }
    chunk_flush(f);
    return !f->oom;
}

/* ---- `"...%d..." % args` ---------------------------------------------- */

static bool
parse_percents(tc_t *tc, const velo_ast_node_t *node, const char *body,
               size_t blen, fmt_t *f)
{
    int next = 0;
    size_t i = 0;
    while (i < blen) {
        char c = body[i];
        if (c == '\\' && i + 1 < blen) {
            buf_put(f, body + i, 2);
            i += 2;
            continue;
        }
        if (c != '%') {
            buf_put(f, &c, 1);
            i++;
            continue;
        }
        i++;
        if (i >= blen) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "incomplete '%%' format (write '%%%%' for a percent)");
            return false;
        }
        if (body[i] == '%') {
            buf_put(f, "%", 1);
            i++;
            continue;
        }
        if (body[i] == '(') {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%%(name)s' is not supported: use an f-string");
            return false;
        }
        bool minus = false;
        bool zero = false;
        for (; i < blen; i++) {
            if (body[i] == '-') {
                minus = true;
            } else if (body[i] == '0') {
                zero = true;
            } else if (body[i] == '+' || body[i] == ' ' || body[i] == '#') {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "the '%c' flag is not supported (format specs have no "
                        "sign or '#' yet)",
                        body[i]);
                return false;
            } else {
                break;
            }
        }
        char width[16];
        size_t wn = 0;
        while (i < blen && body[i] >= '0' && body[i] <= '9' &&
               wn < sizeof(width) - 1) {
            width[wn++] = body[i++];
        }
        if (i < blen && body[i] == '*') {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a '*' width is not supported: write the width");
            return false;
        }
        char prec[16];
        size_t pn = 0;
        bool has_prec = false;
        if (i < blen && body[i] == '.') {
            has_prec = true;
            i++;
            while (i < blen && body[i] >= '0' && body[i] <= '9' &&
                   pn < sizeof(prec) - 1) {
                prec[pn++] = body[i++];
            }
            if (pn == 0) {
                prec[pn++] = '0';
            }
        }
        while (i < blen &&
               (body[i] == 'h' || body[i] == 'l' || body[i] == 'L')) {
            i++;
        }
        if (i >= blen) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "incomplete '%%' format (no conversion character)");
            return false;
        }
        char conv = body[i++];
        char spec[48];
        size_t sn = 0;
        bool wrap = false;
        bool num = true;
        switch (conv) {
        case 's':
            wrap = true;
            num = false;
            break;
        case 'd':
        case 'i':
        case 'u':
            conv = 'd';
            break;
        case 'x':
        case 'X':
        case 'o':
        case 'f':
        case 'e':
        case 'g':
            break;
        default:
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "the '%%%c' conversion is not supported: use %%s %%d "
                    "%%i %%f %%x %%X %%o %%e %%g, or an f-string",
                    conv);
            return false;
        }
        bool is_float = conv == 'f' || conv == 'e' || conv == 'g';
        if (has_prec && num && !is_float) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a precision on '%%%c' is not supported (it zero-pads "
                    "in C); use a width with the '0' flag",
                    conv);
            return false;
        }
        if (wn > 0) {
            if (minus) {
                spec[sn++] = '<';
            } else if (!num) {
                spec[sn++] = '>';
            } else if (zero) {
                spec[sn++] = '0';
            }
            memcpy(spec + sn, width, wn);
            sn += wn;
        }
        if (has_prec) {
            spec[sn++] = '.';
            memcpy(spec + sn, prec, pn);
            sn += pn;
        }
        if (num) {
            spec[sn++] = conv;
        }
        chunk_flush(f);
        piece_push(f, spec, sn, next++, wrap);
    }
    chunk_flush(f);
    return !f->oom;
}

/* ---- building the concatenation --------------------------------------- */

typedef struct {
    velo_ast_node_t **items;      /* the arguments (moved out on first use) */
    const velo_ast_node_t *tuple; /* a tuple-typed `%` operand, or NULL */
    size_t nargs;
    const velo_ast_node_t **taken; /* per argument: the node moved out */
} args_t;

/* Argument @p i: the first use MOVES the checked node (a node the checker
 * already registered must outlive the rewrite), a repeated use clones it. */
static velo_ast_node_t *
arg_copy(args_t *a, size_t i)
{
    if (a->tuple != NULL) {
        return tc_tuple_pos(a->tuple, (uint32_t)i);
    }
    if (a->taken[i] != NULL) {
        return velo_ast_clone(a->taken[i]);
    }
    velo_ast_node_t *n = a->items[i];
    a->items[i] = NULL;
    a->taken[i] = n;
    return n;
}

static velo_ast_node_t *
part_hole(tc_t *tc, const velo_ast_node_t *at, const piece_t *p,
          velo_ast_node_t *arg)
{
    if (arg == NULL) {
        return NULL;
    }
    if (p->wrap_str) {
        arg = derive_builtin_call(at, "str", 3, arg);
        if (arg == NULL || p->len == 0) {
            return arg;
        }
    } else if (p->len == 0) {
        return derive_builtin_call(at, "str", 3, arg);
    }
    velo_ast_node_t *call = derive_builtin_call(at, "format", 6, arg);
    velo_ast_node_t *spec =
        call != NULL ? derive_string(tc, at, p->text, p->len) : NULL;
    if (spec == NULL || !ast_items_append(&call->items, spec)) {
        velo_ast_free(spec);
        velo_ast_free(call);
        return NULL;
    }
    return call;
}

/* Rewrite @p node in place into the concatenation of @p f's pieces, then
 * re-check it. The old children are freed only once the new tree is built. */
static type_t
commit(tc_t *tc, velo_ast_node_t *node, fmt_t *f, args_t *a)
{
    velo_ast_node_t *acc = NULL;
    bool ok = true;
    size_t parts = 0;
    for (size_t i = 0; i < f->n && ok; i++) {
        const piece_t *p = &f->v[i];
        velo_ast_node_t *part;
        if (p->arg < 0) {
            if (p->len == 0 && parts > 0) {
                continue;
            }
            part = derive_string(tc, node, p->text, p->len);
        } else {
            if (parts == 0) { /* the concatenation starts on a str */
                acc = derive_string(tc, node, "", 0);
                ok = acc != NULL;
                parts++;
            }
            part =
                ok ? part_hole(tc, node, p, arg_copy(a, (size_t)p->arg)) : NULL;
        }
        ok = ok && part != NULL;
        if (ok) {
            acc =
                acc == NULL ? part : derive_bin(node, VELO_TOK_PLUS, acc, part);
            ok = acc != NULL;
            parts++;
        }
    }
    if (ok && parts < 2) {
        velo_ast_node_t *empty = derive_string(tc, node, "", 0);
        acc =
            empty == NULL ? NULL : derive_bin(node, VELO_TOK_PLUS, acc, empty);
        ok = acc != NULL;
    }
    if (!ok) {
        velo_ast_free(acc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_STRING);
    }
    velo_ast_free(node->a);
    velo_ast_free(node->b);
    for (size_t i = 0; i < node->items.count; i++) {
        velo_ast_free(node->items.items[i]);
    }
    free((void *)node->items.items);
    node->items.items = NULL;
    node->items.count = 0;
    node->items.cap = 0;
    node->kind = VELO_AST_BINARY;
    node->op = VELO_TOK_PLUS;
    node->a = acc->a;
    node->b = acc->b;
    node->text = NULL;
    node->text_len = 0;
    node->flag = false;
    node->aux = -1;
    acc->a = NULL;
    acc->b = NULL;
    velo_ast_free(acc);
    return check_expr(tc, node);
}

/* ---- the two entry points ---------------------------------------------- */

static type_t
format_method(tc_t *tc, const velo_ast_node_t *node)
{
    const velo_ast_node_t *lit = node->a->a;
    size_t nargs = node->items.count;
    if (tc->quiet) {
        for (size_t i = 0; i < nargs; i++) {
            (void)check_expr(tc, node->items.items[i]);
        }
        return scalar(TY_STRING);
    }
    const char *body;
    size_t blen;
    if (lit->kind != VELO_AST_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "format() needs a string literal receiver: use an "
                "f-string, or format(x, \"spec\") for one value");
        return scalar(TY_STRING);
    }
    if (!literal_body(lit, &body, &blen)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "format() needs a plain \"...\" literal (not raw or "
                "triple-quoted)");
        return scalar(TY_STRING);
    }
    for (size_t i = 0; i < nargs; i++) {
        const velo_ast_node_t *x = node->items.items[i];
        if (x->kind == VELO_AST_KWARG ||
            (x->kind == VELO_AST_UNARY &&
             (x->op == VELO_TOK_STAR || x->op == VELO_TOK_STARSTAR))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, x,
                    "format() takes positional arguments only: use an "
                    "f-string");
            return scalar(TY_STRING);
        }
    }
    fmt_t f = {0};
    if (!parse_braces(tc, node, body, blen, &f)) {
        if (f.oom) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        }
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    /* Field-count rules: every field names an argument, every argument is
     * used, and an impure argument runs once and in field order. */
    int *uses = (int *)calloc(nargs > 0 ? nargs : 1, sizeof(int));
    if (uses == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    const char *why = NULL;
    size_t holes = 0;
    bool in_order = true;
    for (size_t i = 0; i < f.n && why == NULL; i++) {
        if (f.v[i].arg < 0) {
            continue;
        }
        if ((size_t)f.v[i].arg >= nargs) {
            why = "the format string has more fields than arguments";
            break;
        }
        uses[f.v[i].arg]++;
        in_order = in_order && (size_t)f.v[i].arg == holes;
        holes++;
    }
    for (size_t i = 0; i < nargs && why == NULL; i++) {
        if (uses[i] == 0) {
            why = "an argument is never used by the format string";
        }
    }
    bool pure = true;
    bool once = true;
    for (size_t i = 0; i < nargs && why == NULL; i++) {
        pure = pure && arg_is_inert(node->items.items[i]);
        once = once && uses[i] == 1;
    }
    if (why == NULL && !pure && !(once && in_order)) {
        why = "an argument with side effects must be used exactly once, in "
              "field order (or bind it to a name first)";
    }
    free(uses);
    if (why == NULL && nargs > 1) {
        why = late_action_hint(tc, node->items.items, nargs, NULL);
    }
    if (why != NULL) {
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s", why);
        }
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    const velo_ast_node_t **taken =
        (const velo_ast_node_t **)calloc(nargs > 0 ? nargs : 1, sizeof(*taken));
    if (taken == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    args_t a = {node->items.items, NULL, nargs, taken};
    type_t r = commit(tc, (velo_ast_node_t *)node, &f, &a);
    free((void *)taken);
    fmt_free(&f);
    return r;
}

static type_t
format_percent(tc_t *tc, const velo_ast_node_t *node)
{
    const velo_ast_node_t *lit = node->a;
    const velo_ast_node_t *rhs = node->b;
    type_t rt = {0};
    bool have_rt = false;
    if (!tc->quiet && rhs->kind == VELO_AST_TUPLE && rhs->items.count > 1) {
        /* Before the check: it rewrites list operators in place. Unless an
         * enclosing argument's probe checked the tuple already: then the
         * item types are read off it, not walked again. */
        const type_t *typed = NULL;
        if (tc_is_armed(tc, rhs)) {
            rt = check_expr(tc, rhs);
            have_rt = true;
            typed = tuple_type_of_items(rt, rhs->items.count) ? &rt : NULL;
        }
        const char *why =
            late_action_hint(tc, rhs->items.items, rhs->items.count, typed);
        if (why != NULL) {
            if (!tc->failed) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s", why);
            }
            return scalar(TY_STRING);
        }
    }
    if (!have_rt) {
        rt = check_expr(tc, rhs);
    }
    if (tc->quiet || tc->failed) {
        return scalar(TY_STRING);
    }
    const char *body;
    size_t blen;
    if (!literal_body(lit, &body, &blen)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%%' formatting needs a plain \"...\" literal (not raw or "
                "triple-quoted): use an f-string");
        return scalar(TY_STRING);
    }
    args_t a = {NULL, NULL, 1, NULL};
    if (rhs->kind == VELO_AST_TUPLE) {
        a.items = rhs->items.items;
        a.nargs = rhs->items.count;
    } else if (rt.kind == TY_TUPLE) {
        if (rt.nelems == 0 || rt.nelems > 16 || rt.elems == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%%' formatting takes a tuple of 1 to 16 values");
            return scalar(TY_STRING);
        }
        if (!tc_tuple_operand_pure(rhs)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%%' formatting over a computed tuple needs a name, "
                    "field, constant-index read or tuple literal: bind the "
                    "tuple to a name first");
            return scalar(TY_STRING);
        }
        a.tuple = rhs;
        a.nargs = rt.nelems;
    } else {
        a.items = &((velo_ast_node_t *)node)->b;
    }
    fmt_t f = {0};
    if (!parse_percents(tc, node, body, blen, &f)) {
        if (f.oom) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        }
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    size_t holes = 0;
    for (size_t i = 0; i < f.n; i++) {
        holes += f.v[i].arg >= 0 ? 1 : 0;
    }
    if (holes != a.nargs) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%%' format has %zu conversion(s) but %zu value(s)", holes,
                a.nargs);
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    /* The values are typed: the concatenation's check reads them armed. */
    if (a.tuple == NULL && rhs->kind != VELO_AST_TUPLE) {
        tc_arm_checked_arg(tc, rhs, rt);
    } else if (a.tuple == NULL && tuple_type_of_items(rt, a.nargs)) {
        for (size_t i = 0; i < a.nargs; i++) {
            tc_arm_checked_arg(tc, a.items[i], *rt.elems[i]);
        }
    }
    a.taken = (const velo_ast_node_t **)calloc(a.nargs > 0 ? a.nargs : 1,
                                               sizeof(*a.taken));
    if (a.taken == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        fmt_free(&f);
        return scalar(TY_STRING);
    }
    type_t r = commit(tc, (velo_ast_node_t *)node, &f, &a);
    free((void *)a.taken);
    fmt_free(&f);
    return r;
}

/* What the probes armed and the rewrite did not read dies with the call. */
type_t
tc_format_method(tc_t *tc, const velo_ast_node_t *node)
{
    const size_t mark = tc->narmed;
    type_t t = format_method(tc, node);
    tc->narmed = mark;
    return t;
}

type_t
tc_format_percent(tc_t *tc, const velo_ast_node_t *node)
{
    const size_t mark = tc->narmed;
    type_t t = format_percent(tc, node);
    tc->narmed = mark;
    return t;
}
