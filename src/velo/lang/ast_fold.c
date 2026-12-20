/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_fold.c
 * @brief Compile-time integer and float-to-int constant folding over AST
 * expressions (velo_ast_fold_int, velo_ast_fold_spine_prefix,
 * velo_ast_fold_f2i, velo_ast_is_bool_form).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/lang/float_ops.h" /* velo_ast_fold_f2i (velo_lang_f2i) */
#include "velo/lang/int_ops.h"   /* velo_ast_fold_int's wrapping arithmetic */
#include "velo/lang/string.h"    /* velo_lang_parse_int/float_literal */

/* Did the wrapping `+`/`-`/`*` that produced @p r from @p a and @p b leave the
 * int64 range (the C signed form would be a constant overflow)? Sign tests on
 * the already-wrapped result; the multiply guards its own `-1`/INT64_MIN
 * division before testing `r / a`. */
static bool
fold_add_wrapped(int64_t a, int64_t b, int64_t r)
{
    return ((a ^ r) & (b ^ r)) < 0;
}

static bool
fold_sub_wrapped(int64_t a, int64_t b, int64_t r)
{
    return ((a ^ b) & (a ^ r)) < 0;
}

static bool
fold_mul_wrapped(int64_t a, int64_t b, int64_t r)
{
    if (a == -1) {
        return b == INT64_MIN;
    }
    if (b == -1) {
        return a == INT64_MIN;
    }
    return a != 0 && r / a != b;
}

/* The bool-valued and conditional forms of THE constant fold:
 * a bool literal, `not`, `and`/`or`, a chained comparison and `X if C else Y`.
 * A bool folds to 0/1 -- the VM's own bool->int rule (`True + 1` is 2) -- so
 * an enclosing `+ - *` sees the SAME value the runtime adds, and wraps when
 * `(1 < 2) + INT64_MAX` does. All of them SHORT-CIRCUIT like the runtime: an
 * operand or arm the value does not depend on is never folded, so a dead
 * `1 // 0` or a non-constant never blocks the fold and never sets `wrapped`.
 * A bool result is never itself a wrap, but a wrap INSIDE a folded
 * comparison still sets `wrapped`, so codegen prints that bool node as its
 * folded 0/1 (C accepts the literal where a bool is expected). */
static velo_ast_fold_t
fold_bool_form(const velo_ast_node_t *e, velo_ast_fold_ctx_t *fc, int64_t *out)
{
    int64_t v = 0;
    velo_ast_fold_t r;
    switch (e->kind) {
    case VELO_AST_BOOL:
        *out = e->flag ? 1 : 0;
        return VELO_AST_FOLD_OK;
    case VELO_AST_COND:
        r = velo_ast_fold_int(e->a, fc, &v);
        if (r != VELO_AST_FOLD_OK) {
            return r;
        }
        return velo_ast_fold_int(v != 0 ? e->b : e->c, fc, out);
    case VELO_AST_CHAIN:
        /* Folded over its operands, a comparison at a time (the links are
         * the checker's and may not exist yet); `in` never folds. */
        for (size_t i = 0; i < (size_t)e->aux; i++) {
            int64_t a = 0;
            int64_t b = 0;
            velo_ast_chain_op_t code = velo_ast_chain_op(e, i);
            if (code == VELO_AST_CHAIN_OP_IN ||
                code == VELO_AST_CHAIN_OP_NOT_IN) {
                return VELO_AST_FOLD_NOT_CONST;
            }
            r = velo_ast_fold_int(e->items.items[i], fc, &a);
            if (r != VELO_AST_FOLD_OK) {
                return r;
            }
            r = velo_ast_fold_int(e->items.items[i + 1], fc, &b);
            if (r != VELO_AST_FOLD_OK) {
                return r;
            }
            bool ok = code == VELO_AST_CHAIN_OP_LT   ? a < b
                      : code == VELO_AST_CHAIN_OP_LE ? a <= b
                      : code == VELO_AST_CHAIN_OP_GT ? a > b
                      : code == VELO_AST_CHAIN_OP_GE ? a >= b
                      : code == VELO_AST_CHAIN_OP_EQ ? a == b
                                                     : a != b;
            if (!ok) {
                *out = 0;
                return VELO_AST_FOLD_OK;
            }
        }
        *out = 1;
        return VELO_AST_FOLD_OK;
    case VELO_AST_UNARY:
        r = velo_ast_fold_int(e->a, fc, &v);
        if (r == VELO_AST_FOLD_OK) {
            *out = v == 0;
        }
        return r;
    default:
        break;
    }
    /* BINARY `and` / `or`. */
    const bool is_and = e->op == VELO_TOK_KW_AND;
    r = velo_ast_fold_int(e->a, fc, &v);
    if (r != VELO_AST_FOLD_OK) {
        return r;
    }
    if (is_and ? v == 0 : v != 0) {
        *out = v != 0;
        return VELO_AST_FOLD_OK;
    }
    r = velo_ast_fold_int(e->b, fc, &v);
    if (r == VELO_AST_FOLD_OK) {
        *out = v != 0;
    }
    return r;
}

bool
velo_ast_is_bool_form(const velo_ast_node_t *e)
{
    if (e == NULL) {
        return false;
    }
    switch (e->kind) {
    case VELO_AST_BOOL:
    case VELO_AST_CHAIN:
        return true;
    case VELO_AST_UNARY:
        return e->op == VELO_TOK_KW_NOT;
    case VELO_AST_BINARY:
        switch (e->op) {
        case VELO_TOK_KW_AND:
        case VELO_TOK_KW_OR:
        case VELO_TOK_EQ:
        case VELO_TOK_NE:
        case VELO_TOK_LT:
        case VELO_TOK_LE:
        case VELO_TOK_GT:
        case VELO_TOK_GE:
            return true;
        case VELO_TOK_AMP:
        case VELO_TOK_PIPE:
        case VELO_TOK_CARET:
            /* `True & x`, `a | b`, `p ^ q` over two bool forms is a bool. */
            return velo_ast_is_bool_form(e->a) && velo_ast_is_bool_form(e->b);
        default:
            return false;
        }
    default:
        return false;
    }
}

/* The operator step of velo_ast_fold_int for BINARY @p e over its folded
 * operands @p l and @p r. */
static velo_ast_fold_t
fold_binop(const velo_ast_node_t *e, int64_t l, int64_t r,
           velo_ast_fold_ctx_t *fc, int64_t *out)
{
    bool wrapped = false;
    switch (e->op) {
    case VELO_TOK_PLUS:
        *out = velo_lang_iadd(l, r);
        wrapped = fold_add_wrapped(l, r, *out);
        break;
    case VELO_TOK_MINUS:
        *out = velo_lang_isub(l, r);
        wrapped = fold_sub_wrapped(l, r, *out);
        break;
    case VELO_TOK_STAR:
        *out = velo_lang_imul(l, r);
        wrapped = fold_mul_wrapped(l, r, *out);
        break;
    case VELO_TOK_EQ:
        *out = l == r;
        break;
    case VELO_TOK_NE:
        *out = l != r;
        break;
    case VELO_TOK_LT:
        *out = l < r;
        break;
    case VELO_TOK_LE:
        *out = l <= r;
        break;
    case VELO_TOK_GT:
        *out = l > r;
        break;
    case VELO_TOK_GE:
        *out = l >= r;
        break;
    case VELO_TOK_AMP:
        *out = l & r;
        break;
    case VELO_TOK_PIPE:
        *out = l | r;
        break;
    case VELO_TOK_CARET:
        *out = l ^ r;
        break;
    case VELO_TOK_SLASHSLASH:
    case VELO_TOK_PERCENT:
        /* `//`, NOT `/`: `7 / 2` is 3.5 in velo (float division), so folding
         * `/` would say 3 where the runtime says 3.5. Both FLOOR like Python
         * (the result of `%` takes the divisor's sign) where C truncates;
         * velo_lang_ifloordiv/imod own that, INT64_MIN `a / -1` guard
         * included. Neither is a C constant overflow (codegen emits both as
         * checked helper calls), so neither sets `wrapped`. */
        if (r == 0) {
            if (fc != NULL) {
                fc->bad = e;
            }
            return VELO_AST_FOLD_DIV_ZERO;
        }
        *out = e->op == VELO_TOK_SLASHSLASH ? velo_lang_ifloordiv(l, r)
                                            : velo_lang_imod(l, r);
        break;
    default:
        return VELO_AST_FOLD_NOT_CONST;
    }
    if (wrapped && fc != NULL) {
        fc->wrapped = true;
    }
    return VELO_AST_FOLD_OK;
}

/* A flat chain folded in a loop: the leftmost operand first,
 * then each spine node's step applied bottom-up. `and` / `or` keep their
 * short-circuit (a dead right operand is never folded, so it cannot turn the
 * answer into an error); every other operator folds its right operand and
 * goes through fold_binop. Always used for a chain, whatever its length, so
 * there is one path and no length at which the recursion takes over. */
static velo_ast_fold_t
fold_spine(const velo_ast_node_t **spine, size_t ns, velo_ast_fold_ctx_t *fc,
           int64_t *out, size_t *ok_from, bool *ok_wrapped)
{
    int64_t v = 0;
    velo_ast_fold_t res = velo_ast_fold_int(spine[ns - 1]->a, fc, &v);
    *ok_from = ns;
    *ok_wrapped = false;
    for (size_t k = ns; res == VELO_AST_FOLD_OK && k-- > 0;) {
        const velo_ast_node_t *node = spine[k];
        if (node->op == VELO_TOK_KW_AND || node->op == VELO_TOK_KW_OR) {
            bool decided = node->op == VELO_TOK_KW_AND ? v == 0 : v != 0;
            if (decided) {
                v = v != 0;
            } else {
                int64_t r = 0;
                res = velo_ast_fold_int(node->b, fc, &r);
                v = r != 0;
            }
        } else {
            int64_t r = 0;
            res = velo_ast_fold_int(node->b, fc, &r);
            if (res == VELO_AST_FOLD_OK) {
                res = fold_binop(node, v, r, fc, &v);
            }
        }
        if (res == VELO_AST_FOLD_OK) {
            *ok_from = k;
            *ok_wrapped = fc != NULL && fc->wrapped;
            *out = v;
        }
    }
    return res;
}

static velo_ast_fold_t
fold_chain(const velo_ast_node_t *top, velo_ast_fold_ctx_t *fc, int64_t *out)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(top, &spine, &ns)) {
        return VELO_AST_FOLD_NOT_CONST;
    }
    int64_t v = 0;
    size_t ok_from = 0;
    bool ok_wrapped = false;
    velo_ast_fold_t res = fold_spine(spine, ns, fc, &v, &ok_from, &ok_wrapped);
    free((void *)spine);
    if (res == VELO_AST_FOLD_OK) {
        *out = v;
    }
    return res;
}

size_t
velo_ast_fold_spine_prefix(const velo_ast_node_t *const *spine, size_t ns,
                           int64_t *out, bool *wrapped)
{
    velo_ast_fold_ctx_t fc = {0};
    size_t ok_from = ns;
    *wrapped = false;
    if (ns > 0) {
        (void)fold_spine((const velo_ast_node_t **)spine, ns, &fc, out,
                         &ok_from, wrapped);
    }
    return ok_from;
}

velo_ast_fold_t
velo_ast_fold_int(const velo_ast_node_t *e, velo_ast_fold_ctx_t *fc,
                  int64_t *out)
{
    if (e == NULL) {
        return VELO_AST_FOLD_NOT_CONST;
    }
    if (fc != NULL && fc->leaf != NULL) {
        velo_ast_fold_t r = fc->leaf(fc->ctx, e, out);
        if (r != VELO_AST_FOLD_NOT_CONST) {
            return r;
        }
    }
    if (e->kind == VELO_AST_INT) {
        /* A literal that does not PARSE is a fault, not a runtime expression:
         * the author wrote an int and it does not fit one. The offending NODE
         * goes out through `bad`, because the fault may sit arbitrarily deep
         * under the caller's operand. */
        if (velo_lang_parse_int_literal(e->text, e->text_len, out)) {
            return VELO_AST_FOLD_OK;
        }
        if (fc != NULL) {
            fc->bad = e;
        }
        return VELO_AST_FOLD_BAD_LITERAL;
    }
    if (e->kind == VELO_AST_UNARY && e->op == VELO_TOK_MINUS) {
        velo_ast_fold_t r = velo_ast_fold_int(e->a, fc, out);
        if (r == VELO_AST_FOLD_OK) {
            /* `-<INT literal>` is how INT64_MIN is SPELLED
             * (`-0x8000000000000000`), and codegen prints it as
             * one literal, so only a `-` over a non-literal operand wraps. */
            if (*out == INT64_MIN && e->a->kind != VELO_AST_INT && fc != NULL) {
                fc->wrapped = true;
            }
            *out = velo_lang_ineg(*out);
        }
        return r;
    }
    if (e->kind == VELO_AST_UNARY && e->op == VELO_TOK_TILDE) {
        /* Int `~`: never a C overflow itself, but a `+ - *` or
         * `-` ABOVE it is (`(~INT64_MAX) + -63` is a constant overflow the
         * fold must see through to wrap it). Only an INT-literal tree reaches
         * here, so this is never the @flags enum's bounded complement. */
        velo_ast_fold_t r = velo_ast_fold_int(e->a, fc, out);
        if (r == VELO_AST_FOLD_OK) {
            *out = ~*out;
        }
        return r;
    }
    if (velo_ast_is_chain(e)) {
        return fold_chain(e, fc, out);
    }
    /* The comparison BINARYs are bool forms too, but fold in the main switch
     * below; everything else bool-valued is fold_bool_form's. */
    if (e->kind == VELO_AST_COND ||
        (velo_ast_is_bool_form(e) &&
         !(e->kind == VELO_AST_BINARY && e->op != VELO_TOK_KW_AND &&
           e->op != VELO_TOK_KW_OR))) {
        return fold_bool_form(e, fc, out);
    }
    if (e->kind != VELO_AST_BINARY) {
        return VELO_AST_FOLD_NOT_CONST;
    }
    int64_t l = 0;
    int64_t r = 0;
    velo_ast_fold_t lr = velo_ast_fold_int(e->a, fc, &l);
    if (lr != VELO_AST_FOLD_OK) {
        return lr;
    }
    velo_ast_fold_t rr = velo_ast_fold_int(e->b, fc, &r);
    if (rr != VELO_AST_FOLD_OK) {
        return rr;
    }
    return fold_binop(e, l, r, fc, out);
}

/* A constant float: a FLOAT literal (parsed by the one literal parser both
 * backends emit through), optionally under unary minus. */
static bool
fold_float_const(const velo_ast_node_t *e, double *out)
{
    if (e == NULL) {
        return false;
    }
    if (e->kind == VELO_AST_UNARY && e->op == VELO_TOK_MINUS) {
        if (!fold_float_const(e->a, out)) {
            return false;
        }
        *out = -*out;
        return true;
    }
    return e->kind == VELO_AST_FLOAT &&
           velo_lang_parse_float_literal(e->text, e->text_len, out);
}

velo_ast_fold_t
velo_ast_fold_f2i(const velo_ast_node_t *arg, bool use_round, int64_t *out)
{
    double d = 0.0;
    if (!fold_float_const(arg, &d)) {
        return VELO_AST_FOLD_NOT_CONST;
    }
    int ok = 0;
    int64_t v = use_round ? velo_lang_fround(d, &ok) : velo_lang_f2i(d, &ok);
    if (!ok) {
        return VELO_AST_FOLD_FLOAT_RANGE;
    }
    *out = v;
    return VELO_AST_FOLD_OK;
}
