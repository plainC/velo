/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file parser_stmt.c
 * @brief domain.velo parser: statements and blocks.
 *
 * let and destructuring, simple statements, yield/return, the loops, if and
 * the compile-time @if / @for / @quote forms, while, with, spawn,
 * parse_stmt and the block parsers.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* the internal joint the generator desugar mints */
#include "velo/lang/parser_internal.h"

static velo_ast_node_t *parse_for(parser_t *p);
static velo_ast_node_t *parse_while(parser_t *p);
static velo_ast_node_t *parse_meta_quote_block(parser_t *p);
static velo_ast_node_t *parse_block_body(parser_t *p, velo_ast_node_t *n);
static velo_ast_node_t *parse_assign_rhs(parser_t *p);

/* True when the CURRENT token is the `parallel` soft keyword immediately
 * followed by `for`/`while` — the one lookahead every `parallel` recognition
 * site needs, shared so the RESULT-BINDING sites (slice 2a:
 * `out [: T] = parallel for/while …`, in parse_let and the plain-assign arm of
 * parse_simple_stmt) and the pre-existing bare-statement site in parse_stmt
 * cannot drift onto three different lookaheads for the same construct. */
static bool
parallel_loop_follows(const parser_t *p)
{
    return check_ident_kw(p, "parallel") &&
           (peek2(p)->kind == VELO_TOK_KW_FOR ||
            peek2(p)->kind == VELO_TOK_KW_WHILE);
}

/* The `yield from` desugar's minted loop variable. It holds the reserved
 * `___` run, so no user identifier can collide (the same protection every
 * front-end minted name relies on); it never re-lexes, so the lexer's
 * reservation does not fire. */
#define VELO_GEN_IT "yields" VELO_MANGLE_JOINT_INTERNAL "it"

/* The removed exception surface names its replacements. Each message must
 * fit the diagnostic buffer whole: a truncated one loses the doc pointer. */
#define VELO_PARSER_REMOVED_TRY_MSG                                            \
    "try/except/finally was removed: fault(msg) for a fatal error, "           \
    "'-> T ! E' with fail/!/match for a recoverable one, defer for cleanup "   \
    "(docs/lang/error-model.md)"
#define VELO_PARSER_REMOVED_RAISE_MSG                                          \
    "'raise' was removed: fault(msg) for a fatal error, '-> T ! E' with "      \
    "fail/!/match for a recoverable one (docs/lang/error-model.md)"
_Static_assert(sizeof VELO_PARSER_REMOVED_TRY_MSG <= VELO_PARSER_ERROR_MAX,
               "the removed-try diagnostic must fit the parser buffer");
_Static_assert(sizeof VELO_PARSER_REMOVED_RAISE_MSG <= VELO_PARSER_ERROR_MAX,
               "the removed-raise diagnostic must fit the parser buffer");

/* A synthesized IDENT with STATIC text @p name (nodes borrow lexemes, so a
 * static literal is safe — the with-file desugar's `close` is the
 * precedent). NULL on OOM (p->failed set by new_node). */
static velo_ast_node_t *
gen_ident(parser_t *p, const char *name, uint32_t line, uint32_t col)
{
    velo_ast_node_t *n = new_node(p, VELO_AST_IDENT, line, col);
    if (n != NULL) {
        n->text = name;
        n->text_len = (uint32_t)strlen(name);
    }
    return n;
}

/* A VELO_AST_YIELD statement carrying @p val — the body form both backends
 * lower (slice 1: an eager collect on both; the PLANNED lazy slice makes a
 * direct for-in pull instead). Owns @p val either way (freed on OOM). */
static velo_ast_node_t *
gen_yield_stmt(parser_t *p, velo_ast_node_t *val, uint32_t line, uint32_t col)
{
    velo_ast_node_t *stmt = new_node(p, VELO_AST_YIELD, line, col);
    if (stmt == NULL) {
        velo_ast_free(val);
        return NULL;
    }
    stmt->a = val;
    return stmt;
}

/* let := ['mut'] IDENT [':' type] [ '=' expr ]. @p mutable is set when a `mut`
 * prefix was consumed (flag = mutable; a binding is immutable by default and
 * its value cannot be mutated in place). The type is optional so a `mut x = e`
 * inferred binding is a LET too. Caller positioned the cursor at IDENT. */
static velo_ast_node_t *
parse_let(parser_t *p, bool mutable)
{
    const velo_token_t *name = parser_advance(p); /* IDENT */
    velo_ast_node_t *n = new_node(p, VELO_AST_LET, name->line, name->col);
    if (n == NULL) {
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->flag = mutable;
    if (parser_accept(p, VELO_TOK_COLON)) {
        n->a = parse_value_type(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (parser_accept(p, VELO_TOK_ASSIGN)) {
        /* `out [: T] = parallel for/while …` (docs/parallel-for.md §10.1):
         * the RESULT-BINDING form. The statement this line produces is the
         * FOR/WHILE node itself (is_parallel=true, result_name/result_type set
         * from what this LET had already parsed), not a LET wrapping it —
         * VELO_AST_FOR/WHILE is not a valid RHS expression, so parse_expr below
         * can never reach it. `n->text` is a borrowed slice (into the token
         * source), so handing it to the loop node as `result_name` needs no
         * re-copy or extra ownership — same as `label`/`label_len` elsewhere on
         * this node kind. `n->a` (the parsed annotation, OWNED by `n`) is
         * detached before `n` is freed, so ownership transfers cleanly to the
         * loop's `result_type`. */
        if (parallel_loop_follows(p)) {
            /* A parallel-for result is produced ONCE by the loop and is
             * immutable — `mut` on it is a misleading no-op, so reject it the
             * way the language rejects other misleading no-ops (a reassigned
             * loop variable). Review nit. */
            if (mutable) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "a parallel for result is immutable (it is "
                            "produced once by the loop); drop `mut`");
            }
            parser_advance(p); /* consume `parallel` */
            velo_ast_node_t *loop =
                check(p, VELO_TOK_KW_FOR) ? parse_for(p) : parse_while(p);
            if (loop != NULL) {
                loop->is_parallel = true;
                loop->result_name = n->text;
                loop->result_name_len = n->text_len;
                loop->result_type = n->a;
                n->a = NULL; /* transferred: n's free below must not free it */
            }
            velo_ast_free(n);
            return loop;
        }
        n->b = parse_assign_rhs(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        if (check(p, VELO_TOK_ASSIGN)) {
            /* A chained store declares nothing: each target keeps its own
             * binding rule, which a `mut` or an annotation would blur. */
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "a chained assignment cannot declare a binding "
                        "(`mut` or an annotation); declare it on its own "
                        "line first");
        }
    }
    return n;
}

/* Is @p t a starred target, `*rest` (a UNARY STAR the bare target list
 * of parse_simple_stmt builds; desugar_unpack consumes it)? */
static bool
unpack_is_star(const velo_ast_node_t *t)
{
    return t != NULL && t->kind == VELO_AST_UNARY && t->op == VELO_TOK_STAR &&
           t->a != NULL;
}

/* An assignment target the destructuring and chained desugars accept: a
 * name, an element store `xs[i]`, a field store `p.f`, or a parenthesized or
 * bracketed list of those, nested to any depth, at most one item of a list
 * starred (`*rest`, never itself a list). NULL when @p t is one; else the
 * first node that is not, with *@p why the reason. */
static const velo_ast_node_t *
unpack_bad_target(const velo_ast_node_t *t, const char **why)
{
    switch (t->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INDEX:
    case VELO_AST_ATTR:
        return NULL;
    case VELO_AST_TUPLE:
    case VELO_AST_LIST: {
        const velo_ast_node_t *star = NULL;
        for (size_t i = 0; i < t->items.count; i++) {
            const velo_ast_node_t *it = t->items.items[i];
            if (unpack_is_star(it)) {
                if (star != NULL) {
                    *why = "a destructuring assignment takes at most one "
                           "starred target";
                    return it;
                }
                star = it;
                it = it->a;
                if (it->kind == VELO_AST_TUPLE || it->kind == VELO_AST_LIST) {
                    *why = "a starred target must be a name, an element or "
                           "a field";
                    return it;
                }
            }
            const velo_ast_node_t *bad = unpack_bad_target(it, why);
            if (bad != NULL) {
                return bad;
            }
        }
        if (t->items.count == 0) {
            *why = "a destructuring assignment needs at least one target";
            return t;
        }
        return NULL;
    }
    default:
        *why = "an assignment target must be a name, an element (`xs[i]`), "
               "a field (`p.f`) or a list of targets";
        return t;
    }
}

/* A BLOCK holding `<tmp> = rhs` (`mut` when @p mutable) for a fresh
 * per-site temporary (see parser_t.unpack_seq; its lexeme is owned by the
 * PROGRAM: it exists in no source file), with *@p tmp / *@p tlen naming it.
 * Owns @p rhs; NULL on OOM. */
static velo_ast_node_t *
unpack_block(parser_t *p, velo_ast_node_t *rhs, uint32_t ln, uint32_t col,
             bool mutable, const char **tmp, uint32_t *tlen)
{
    char nm[32];
    int nlen =
        snprintf(nm, sizeof nm, VELO_MANGLE_UNPACK_TEMP "%u", p->unpack_seq++);
    *tmp = p->program != NULL ? velo_ast_own_text(p->program, nm, (size_t)nlen)
                              : NULL;
    *tlen = (uint32_t)nlen;
    velo_ast_node_t *let = new_node(p, VELO_AST_LET, ln, col);
    velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, ln, col);
    if (*tmp == NULL || let == NULL || blk == NULL) {
        velo_ast_free(rhs);
        velo_ast_free(let);
        velo_ast_free(blk);
        fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return NULL;
    }
    let->text = *tmp;
    let->text_len = *tlen;
    let->flag = mutable;
    let->b = rhs;
    adopt(p, &blk->items, let);
    return blk;
}

/* Index lexemes 0..16 — static, like the with-file desugar's "close"
 * (TC_MAX_TUPLE_ARITY caps real programs at 16 positions). */
static const char *const k_unpack_idx[] = {"0",  "1",  "2",  "3",  "4",  "5",
                                           "6",  "7",  "8",  "9",  "10", "11",
                                           "12", "13", "14", "15", "16"};

/* An INT node for @p v (at most 16) at @p at's position, negated (`-v`, a
 * UNARY MINUS) when @p neg. NULL on OOM. */
static velo_ast_node_t *
unpack_int(parser_t *p, const velo_ast_node_t *at, size_t v, bool neg)
{
    velo_ast_node_t *lit = new_node(p, VELO_AST_INT, at->line, at->col);
    if (lit == NULL) {
        return NULL;
    }
    lit->text = k_unpack_idx[v];
    lit->text_len = (uint32_t)strlen(k_unpack_idx[v]);
    if (!neg) {
        return lit;
    }
    velo_ast_node_t *minus = new_node(p, VELO_AST_UNARY, at->line, at->col);
    if (minus == NULL) {
        velo_ast_free(lit);
        return NULL;
    }
    minus->op = VELO_TOK_MINUS;
    minus->a = lit;
    return minus;
}

/* A read of the unpack temporary @p tmp at @p at's position. NULL on OOM. */
static velo_ast_node_t *
unpack_ref(parser_t *p, const velo_ast_node_t *at, const char *tmp,
           uint32_t tlen)
{
    velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, at->line, at->col);
    if (id != NULL) {
        id->text = tmp; /* PROGRAM-owned */
        id->text_len = tlen;
    }
    return id;
}

/* `<tmp>[v]`, or `<tmp>[-v]` when @p from_end. NULL on OOM. */
static velo_ast_node_t *
unpack_elem(parser_t *p, const velo_ast_node_t *at, const char *tmp,
            uint32_t tlen, size_t v, bool from_end)
{
    velo_ast_node_t *idx = new_node(p, VELO_AST_INDEX, at->line, at->col);
    if (idx == NULL) {
        return NULL;
    }
    idx->a = unpack_ref(p, at, tmp, tlen);
    idx->b = unpack_int(p, at, v, from_end);
    if (p->failed) {
        velo_ast_free(idx);
        return NULL;
    }
    return idx;
}

/* A starred target's value, `<tmp>[k:-j]` (@p k targets before it, @p j
 * after; an absent bound when zero): a new List, so the checker refuses a
 * temporary that is not one (typecheck_expr.c's SLICE arm). NULL on OOM. */
static velo_ast_node_t *
unpack_star_slice(parser_t *p, const velo_ast_node_t *at, const char *tmp,
                  uint32_t tlen, size_t k, size_t j)
{
    velo_ast_node_t *sl = new_node(p, VELO_AST_SLICE, at->line, at->col);
    if (sl == NULL) {
        return NULL;
    }
    sl->a = unpack_ref(p, at, tmp, tlen);
    sl->b = k > 0 ? unpack_int(p, at, k, false) : NULL;
    sl->c = j > 0 ? unpack_int(p, at, j, true) : NULL;
    if (p->failed) {
        velo_ast_free(sl);
        return NULL;
    }
    return sl;
}

/* `name(arg)` with the builtin @p name pinned (a user binding of it must not
 * capture the desugar's call). Owns @p arg; NULL on OOM. */
static velo_ast_node_t *
unpack_builtin_call(parser_t *p, const velo_ast_node_t *at, const char *name,
                    velo_ast_node_t *arg)
{
    velo_ast_node_t *call = new_node(p, VELO_AST_CALL, at->line, at->col);
    velo_ast_node_t *callee = new_node(p, VELO_AST_IDENT, at->line, at->col);
    if (call == NULL || callee == NULL || arg == NULL) {
        velo_ast_free(call);
        velo_ast_free(callee);
        velo_ast_free(arg);
        return NULL;
    }
    callee->text = name;
    callee->text_len = (uint32_t)strlen(name);
    velo_ast_pin_builtin_callee(callee);
    call->a = callee;
    adopt(p, &call->items, arg);
    if (p->failed) {
        velo_ast_free(call);
        return NULL;
    }
    return call;
}

/* A starred destructuring's length check, `if len(<tmp>) < need:
 * fault("not enough values to unpack (expected at least <need>)")`: the
 * targets around the star read their positions from both ends, so a short
 * List would read one element twice instead of faulting. NULL on OOM. */
static velo_ast_node_t *
unpack_star_guard(parser_t *p, const velo_ast_node_t *at, const char *tmp,
                  uint32_t tlen, size_t need)
{
    char msg[80];
    int mlen = snprintf(msg, sizeof msg,
                        "\"not enough values to unpack (expected at least "
                        "%zu)\"",
                        need);
    const char *text = p->program != NULL
                           ? velo_ast_own_text(p->program, msg, (size_t)mlen)
                           : NULL;
    velo_ast_node_t *iff = new_node(p, VELO_AST_IF, at->line, at->col);
    velo_ast_node_t *cmp = new_node(p, VELO_AST_BINARY, at->line, at->col);
    velo_ast_node_t *body = new_node(p, VELO_AST_BLOCK, at->line, at->col);
    velo_ast_node_t *stmt = new_node(p, VELO_AST_EXPR_STMT, at->line, at->col);
    velo_ast_node_t *str = new_node(p, VELO_AST_STRING, at->line, at->col);
    if (text == NULL || iff == NULL || cmp == NULL || body == NULL ||
        stmt == NULL || str == NULL) {
        velo_ast_free(iff);
        velo_ast_free(cmp);
        velo_ast_free(body);
        velo_ast_free(stmt);
        velo_ast_free(str);
        if (!p->failed) {
            fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        return NULL;
    }
    str->text = text;
    str->text_len = (uint32_t)mlen;
    iff->a = cmp;
    iff->b = body;
    cmp->op = VELO_TOK_LT;
    cmp->a = unpack_builtin_call(p, at, "len", unpack_ref(p, at, tmp, tlen));
    cmp->b = unpack_int(p, at, need, false);
    stmt->a = unpack_builtin_call(p, at, "fault", str);
    adopt(p, &body->items, stmt);
    if (p->failed) {
        velo_ast_free(iff);
        return NULL;
    }
    return iff;
}

/* Append `<name> = @p val` to @p blk for a fresh temporary *@p name /
 * *@p len (PROGRAM-owned, like unpack_block's). Owns @p val (NULL: a
 * failed build, p->failed already set). */
static void
unpack_hold(parser_t *p, velo_ast_node_t *blk, const velo_ast_node_t *at,
            velo_ast_node_t *val, const char **name, uint32_t *len)
{
    if (val == NULL) {
        return;
    }
    char nm[32];
    int nlen =
        snprintf(nm, sizeof nm, VELO_MANGLE_UNPACK_TEMP "%u", p->unpack_seq++);
    *name = p->program != NULL ? velo_ast_own_text(p->program, nm, (size_t)nlen)
                               : NULL;
    *len = (uint32_t)nlen;
    velo_ast_node_t *let = new_node(p, VELO_AST_LET, at->line, at->col);
    if (*name == NULL || let == NULL) {
        velo_ast_free(val);
        velo_ast_free(let);
        if (!p->failed) {
            fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        return;
    }
    let->text = *name;
    let->text_len = *len;
    let->b = val;
    adopt(p, &blk->items, let);
}

/* The value of target @p i of @p n (the star at @p star; @p n when none)
 * read off the temporary: `<tmp>[i]` before the star, `<tmp>[-(n-i)]` after
 * it, the star's slice. NULL on OOM. */
static velo_ast_node_t *
unpack_value(parser_t *p, const velo_ast_node_t *at, const char *tmp,
             uint32_t tlen, size_t i, size_t star, size_t n)
{
    if (i == star) {
        return unpack_star_slice(p, at, tmp, tlen, star, n - 1 - i);
    }
    return i < star ? unpack_elem(p, at, tmp, tlen, i, false)
                    : unpack_elem(p, at, tmp, tlen, n - i, true);
}

/* May storing target @p t change what a later read of the right side
 * sees? An element store (`xs[i]`) may store into the List being unpacked,
 * a field store (`p.f`) into a struct whose `__getitem__` reads it, or run
 * a call (`f(xs).f`) that mutates it; a name store cannot. At any depth of
 * a nested target list. */
static bool
unpack_target_may_change(const velo_ast_node_t *t)
{
    if (unpack_is_star(t)) {
        t = t->a;
    }
    if (t->kind == VELO_AST_INDEX || t->kind == VELO_AST_ATTR) {
        return true;
    }
    if (t->kind == VELO_AST_TUPLE || t->kind == VELO_AST_LIST) {
        for (size_t i = 0; i < t->items.count; i++) {
            if (unpack_target_may_change(t->items.items[i])) {
                return true;
            }
        }
    }
    return false;
}

static velo_ast_node_t *desugar_unpack(parser_t *p, velo_ast_node_t *targets,
                                       velo_ast_node_t *rhs);

/* Append to @p blk the store of @p value into @p target: a nested target
 * list desugars recursively, anything else is one ASSIGN at the target's
 * position. Owns both nodes. */
static void
unpack_bind(parser_t *p, velo_ast_node_t *blk, velo_ast_node_t *target,
            velo_ast_node_t *value)
{
    if (target->kind == VELO_AST_TUPLE || target->kind == VELO_AST_LIST) {
        adopt(p, &blk->items, desugar_unpack(p, target, value));
        return;
    }
    velo_ast_node_t *asg =
        new_node(p, VELO_AST_ASSIGN, target->line, target->col);
    if (asg == NULL) {
        velo_ast_free(target);
        velo_ast_free(value);
        return;
    }
    asg->op = VELO_TOK_ASSIGN;
    asg->a = target;
    asg->b = value;
    adopt(p, &blk->items, velo_ast_assign_to_discard(asg));
}

/* Desugar `a, b = rhs` (targets collected as a VELO_AST_TUPLE or LIST; the
 * parenthesized `(a, b) = rhs` lands on the same node, so the spellings
 * cannot drift) into a spliced block:
 *
 *   { <tmp> = rhs;  a = <tmp>[0];  b = <tmp>[1]; }
 *
 * A BLOCK is function-scoped (check_block pushes no name scope), so the
 * targets stay visible after it; the checker's constant-index typing gives
 * each target ITS POSITION's static type, a short tuple its out-of-range
 * diagnostic (a long one check_unpack_arity's), and the rhs is evaluated ONCE
 * and every position read before any store that could change it, by
 * construction (Python's order: the whole right side unpacked, then the
 * targets left to right, so `xs[0], xs[1] = xs[1], xs[0]` swaps and
 * `ys[1], b = ys` reads b from the List as it was). A target
 * list met as one target of a chain (`a, b = c = t`) desugars the same way from
 * the chain's temporary; no backend sees a new construct at all (the with-file
 * discipline). A starred target, `a, *rest, z = xs`, takes the slice between
 * the targets before it (read from the front) and after it (read from the
 * end, `<tmp>[-1]`), behind a length check (unpack_star_guard). Takes
 * ownership of both nodes; the caller has vetted the targets
 * (unpack_bad_target). */
static velo_ast_node_t *
desugar_unpack(parser_t *p, velo_ast_node_t *targets, velo_ast_node_t *rhs)
{
    if (targets->items.count > 16) {
        uint32_t ln = targets->line;
        uint32_t col = targets->col;
        velo_ast_free(targets);
        velo_ast_free(rhs);
        return fail_at(p, VELO_ERROR_LANG_UNEXPECTED, ln, col,
                       "a destructuring assignment is limited to 16 "
                       "targets");
    }
    size_t n = targets->items.count;
    size_t star = n; /* the starred target's position; n when none */
    for (size_t i = 0; i < n; i++) {
        if (unpack_is_star(targets->items.items[i])) {
            star = i;
        }
    }
    uint32_t ln = targets->line;
    uint32_t col = targets->col;
    /* A literal right side is a fresh tuple or List no target can store
     * into, so its positions need no read ahead. */
    bool fresh = rhs->kind == VELO_AST_TUPLE || rhs->kind == VELO_AST_LIST;
    const char *tmp = NULL;
    uint32_t tlen = 0;
    velo_ast_node_t *blk = unpack_block(p, rhs, ln, col, false, &tmp, &tlen);
    if (blk == NULL) {
        velo_ast_free(targets);
        return NULL;
    }
    /* A position read after a store that may change the right side (an
     * element or field store, `ys[1], b = ys`) is read into its own temporary
     * first, behind the star's length check, as Python unpacks the whole
     * right side before any store; the star's slice always is, ahead of
     * that check (it cannot fault, and its List check then names a non-List
     * right side before an index into it does). Other
     * reads stay direct, `a = <tmp>[0]`, the shape the checker's
     * per-member ownership reads (mixed_member). */
    const char *held[16] = {NULL};
    uint32_t hlen[16] = {0};
    bool stores = false;
    if (star < n) {
        velo_ast_node_t *st = targets->items.items[star];
        unpack_hold(p, blk, st, unpack_value(p, st, tmp, tlen, star, star, n),
                    &held[star], &hlen[star]);
        if (n > 1) {
            adopt(p, &blk->items,
                  unpack_star_guard(p, targets, tmp, tlen, n - 1));
        }
    }
    for (size_t i = 0; i < n && !p->failed; i++) {
        velo_ast_node_t *tgt = targets->items.items[i];
        if (i != star && stores) {
            unpack_hold(p, blk, tgt,
                        unpack_value(p, tgt, tmp, tlen, i, star, n), &held[i],
                        &hlen[i]);
        }
        stores = stores || (!fresh && unpack_target_may_change(tgt));
    }
    for (size_t i = 0; i < n && !p->failed; i++) {
        velo_ast_node_t *tgt = targets->items.items[i];
        velo_ast_node_t *val =
            held[i] != NULL ? unpack_ref(p, tgt, held[i], hlen[i])
                            : unpack_value(p, tgt, tmp, tlen, i, star, n);
        if (val == NULL) {
            break; /* p->failed is set */
        }
        targets->items.items[i] = NULL; /* moved into the store */
        if (i == star) {
            velo_ast_node_t *inner = tgt->a;
            tgt->a = NULL;
            velo_ast_free(tgt);
            tgt = inner;
        }
        unpack_bind(p, blk, tgt, val);
    }
    velo_ast_free(targets); /* moved slots are NULL; free-safe */
    if (p->failed) {
        velo_ast_free(blk);
        return NULL;
    }
    return blk;
}

/* Desugar the chained `t0 = t1 = ... = rhs` (@p n targets, each a name, an
 * element or field store, or a target list) into
 *
 *   { mut <tmp> = rhs;  t0 = <tmp>;  t1 = <tmp>; ... }
 *
 * Python's order: the right side once, then the targets left to right, each
 * bound to the SAME value with its own type rule (`fl = g = 2` keeps `g` an
 * int when `fl` is a float). The temporary is `mut`, as in `mut t = v;
 * a = t; m = t`: the targets alias one mutable value, as Python's do, and
 * none of them owns it. Takes ownership of the targets and @p rhs. */
static velo_ast_node_t *
desugar_chain(parser_t *p, velo_ast_node_t **targets, size_t n,
              velo_ast_node_t *rhs)
{
    const char *tmp = NULL;
    uint32_t tlen = 0;
    velo_ast_node_t *blk = unpack_block(p, rhs, targets[0]->line,
                                        targets[0]->col, true, &tmp, &tlen);
    for (size_t i = 0; i < n; i++) {
        velo_ast_node_t *tgt = targets[i];
        targets[i] = NULL;
        velo_ast_node_t *val =
            blk == NULL || p->failed
                ? NULL
                : new_node(p, VELO_AST_IDENT, tgt->line, tgt->col);
        if (val == NULL) {
            velo_ast_free(tgt);
            continue;
        }
        val->text = tmp; /* PROGRAM-owned */
        val->text_len = tlen;
        unpack_bind(p, blk, tgt, val);
    }
    if (p->failed) {
        velo_ast_free(blk);
        return NULL;
    }
    return blk;
}

/* Refuse the walrus bindings from @p base on, made in an assignment TARGET:
 * the value runs before the target (docs/lang/execution-order.md, G15), but
 * the binding is hoisted before the whole statement. The caller asks only
 * when the value, or a part of the statement, can run code, fault or read a
 * name. */
static bool
walrus_refuse_target(parser_t *p, size_t base)
{
    fail_at(p, VELO_ERROR_LANG_SYNTAX, p->wl[base].line, p->wl[base].col,
            "a walrus `:=` in an assignment target is hoisted before the "
            "statement, but the value runs first and can run code or fault: "
            "make it its own statement");
    return true;
}

/* rhs := expr [',' expr]* — a bare comma list on the right of `=` is a
 * tuple, exactly as its parenthesized spelling (`a, b = b, a`). */
static velo_ast_node_t *
parse_assign_rhs(parser_t *p)
{
    velo_ast_node_t *e = parse_expr(p);
    if (p->failed) {
        velo_ast_free(e);
        return NULL;
    }
    if (!check(p, VELO_TOK_COMMA)) {
        return e;
    }
    velo_ast_node_t *t = new_node(p, VELO_AST_TUPLE, e->line, e->col);
    if (t == NULL) {
        velo_ast_free(e);
        return NULL;
    }
    adopt(p, &t->items, e);
    while (!p->failed && parser_accept(p, VELO_TOK_COMMA)) {
        adopt(p, &t->items, parse_expr(p));
    }
    if (p->failed) {
        velo_ast_free(t);
        return NULL;
    }
    return t;
}

/* The multi-target forms: @p first (owned) is the target before the first
 * `=`, @p rhs (owned; NULL after a failed parse) what followed it. Parses
 * any chained rest (`= t2 = ... = value`), vets every target and desugars;
 * a lone @p first is a target list (the caller's plain-store path keeps the
 * single-target ASSIGN). The walrus bindings from @p wl0 on are the
 * statement's, those before @p wlv its targets' (walrus_refuse_target). */
static velo_ast_node_t *
parse_multi_assign(parser_t *p, velo_ast_node_t *first, velo_ast_node_t *rhs,
                   size_t wl0, size_t wlv)
{
    velo_ast_node_t *tg[64];
    size_t n = 0;
    tg[n++] = first;
    while (rhs != NULL && check(p, VELO_TOK_ASSIGN)) {
        if (n == sizeof tg / sizeof tg[0]) {
            velo_ast_free(rhs);
            rhs = NULL;
            fail(p, VELO_ERROR_LANG_UNEXPECTED,
                 "a chained assignment is limited to 64 targets");
            break;
        }
        parser_advance(p); /* '=' */
        tg[n++] = rhs;
        wlv = p->wl_count;
        rhs = parse_assign_rhs(p);
    }
    if (rhs != NULL && wlv > wl0 && p->eff_seen &&
        walrus_refuse_target(p, wl0)) {
        for (size_t i = 0; i < n; i++) {
            velo_ast_free(tg[i]);
        }
        velo_ast_free(rhs);
        return NULL;
    }
    const velo_ast_node_t *bad = NULL;
    const char *why = NULL;
    for (size_t i = 0; rhs != NULL && bad == NULL && i < n; i++) {
        bad = unpack_bad_target(tg[i], &why);
    }
    if (rhs == NULL || bad != NULL) {
        if (bad != NULL) {
            fail_at(p, VELO_ERROR_LANG_UNEXPECTED, bad->line, bad->col, "%s",
                    why);
        }
        for (size_t i = 0; i < n; i++) {
            velo_ast_free(tg[i]);
        }
        velo_ast_free(rhs);
        return NULL;
    }
    if (n == 1) {
        return desugar_unpack(p, first, rhs);
    }
    return desugar_chain(p, tg, n, rhs);
}

/* One item of a statement's bare target list: an expression, or `*target`
 * (a starred target, a UNARY STAR over it; parse_multi_assign vets where it
 * stands). NULL on error. */
static velo_ast_node_t *
parse_unpack_item(parser_t *p)
{
    if (!check(p, VELO_TOK_STAR)) {
        return parse_expr(p);
    }
    const velo_token_t *t = parser_advance(p); /* '*' */
    velo_ast_node_t *n = new_node(p, VELO_AST_UNARY, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    n->op = VELO_TOK_STAR;
    n->a = parse_expr(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

static velo_ast_node_t *
parse_simple_stmt(parser_t *p)
{
    /* `mut` (a soft keyword) introduces a MUTABLE binding — the only place its
     * value may be mutated in place. It must be followed by a binding name. */
    if (check_ident_kw(p, "mut")) {
        parser_advance(p); /* 'mut' */
        if (!check(p, VELO_TOK_IDENT)) {
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "'mut' must be followed by a variable name");
        }
        return parse_let(p, true);
    }
    if (check(p, VELO_TOK_IDENT) && peek2(p)->kind == VELO_TOK_COLON) {
        return parse_let(p, false);
    }
    size_t wl0 = p->wl_count; /* the walrus bindings the targets make */
    velo_ast_node_t *e = parse_unpack_item(p);
    if (p->failed) {
        return NULL;
    }
    if (unpack_is_star(e) && !check(p, VELO_TOK_COMMA)) {
        velo_ast_free(e);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "a starred target must be in a target list "
                    "(`a, *rest = xs`)");
    }
    if (check(p, VELO_TOK_COMMA)) {
        /* `a, b[, c...] = rhs` — the unparenthesized destructuring target
         * list. Only a plain `=` makes sense (`a, b += t` has no reading). */
        velo_ast_node_t *targets = new_node(p, VELO_AST_TUPLE, e->line, e->col);
        if (targets == NULL) {
            velo_ast_free(e);
            return NULL;
        }
        adopt(p, &targets->items, e);
        while (!p->failed && parser_accept(p, VELO_TOK_COMMA)) {
            adopt(p, &targets->items, parse_unpack_item(p));
        }
        if (p->failed || !expect(p, VELO_TOK_ASSIGN,
                                 "'=' after a destructuring target list")) {
            velo_ast_free(targets);
            return NULL;
        }
        size_t wlv = p->wl_count;
        return parse_multi_assign(p, targets, parse_assign_rhs(p), wl0, wlv);
    }
    if (check(p, VELO_TOK_ASSIGN) || velo_token_is_augassign(cur(p)->kind)) {
        const velo_token_t *t = parser_advance(p);
        if (t->kind == VELO_TOK_ASSIGN &&
            (e->kind == VELO_AST_TUPLE || e->kind == VELO_AST_LIST)) {
            /* `(a, b) = rhs` / `[a, b] = rhs` — the bracketed spellings,
             * routed through the SAME desugar so the forms cannot drift. */
            size_t wlv = p->wl_count;
            return parse_multi_assign(p, e, parse_assign_rhs(p), wl0, wlv);
        }
        /* `out = parallel for/while …`: the BARE
         * (unannotated) result-binding form — the annotated spelling is
         * caught earlier, in parse_let, because it always starts with
         * `IDENT ':'`. This statement's target reached here as an ordinary
         * expression (parse_expr, above), so it must be re-checked as a
         * simple name — `xs[0] = parallel for …` or `p.f = parallel for …`
         * have no reading, since a parallel-for result is a fresh binding,
         * never a store through an existing lvalue. Mirrors parse_let's
         * handling: the statement produced here is the FOR/WHILE node
         * itself, not an ASSIGN wrapping it. */
        if (t->kind == VELO_TOK_ASSIGN && parallel_loop_follows(p)) {
            if (e->kind != VELO_AST_IDENT) {
                velo_ast_free(e);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "a parallel for result must bind to a simple "
                            "name");
            }
            if (e->text_len == 1 && e->text[0] == '_') {
                velo_ast_free(e);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "a parallel for result cannot be discarded "
                            "with '_'; bind it to a name");
            }
            const char *rname = e->text;
            uint32_t rname_len = e->text_len;
            parser_advance(p); /* consume `parallel` */
            velo_ast_node_t *loop =
                check(p, VELO_TOK_KW_FOR) ? parse_for(p) : parse_while(p);
            velo_ast_free(e); /* the bare-ident target; text was borrowed */
            if (loop == NULL) {
                return NULL;
            }
            loop->is_parallel = true;
            loop->result_name = rname;
            loop->result_name_len = rname_len;
            return loop;
        }
        velo_ast_node_t *n = new_node(p, VELO_AST_ASSIGN, e->line, e->col);
        if (n == NULL) {
            velo_ast_free(e);
            return NULL;
        }
        n->op = t->kind;
        n->a = e;
        /* A plain `=` runs its value BEFORE the target (an augmented one
         * after it), so the value's walrus may follow the target's effects,
         * and a target's walrus may not precede an effectful value. */
        size_t wlt = p->wl_count;
        size_t reads_t = p->nreads;
        bool efft = p->eff_seen;
        bool plain = t->kind == VELO_TOK_ASSIGN;
        if (plain) {
            p->eff_seen = false;
        }
        n->b = plain ? parse_assign_rhs(p) : parse_expr(p);
        bool effv = p->eff_seen;
        p->eff_seen = efft || effv;
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        if (plain && check(p, VELO_TOK_ASSIGN)) {
            /* `a = b = value`: the chained form; what was read as the value
             * is a target, so its walrus may not follow the first's effects.
             */
            if (efft && p->wl_count > wlt && walrus_refuse_target(p, wlt)) {
                velo_ast_free(n);
                return NULL;
            }
            velo_ast_node_t *first = n->a;
            velo_ast_node_t *rhs = n->b;
            n->a = NULL;
            n->b = NULL;
            velo_ast_free(n);
            return parse_multi_assign(p, first, rhs, wl0, wlt);
        }
        /* A value that reads a name may read the one the target binds, and
         * a walrus of its own hides its reads and effects. */
        if (plain && (effv || p->nreads > reads_t || p->wl_count > wlt) &&
            wlt > wl0 && walrus_refuse_target(p, wl0)) {
            velo_ast_free(n);
            return NULL;
        }
        velo_ast_stamp_str_append(n);
        return velo_ast_assign_to_discard(n);
    }
    velo_ast_node_t *n = new_node(p, VELO_AST_EXPR_STMT, e->line, e->col);
    if (n == NULL) {
        velo_ast_free(e);
        return NULL;
    }
    n->a = e;
    return n;
}

/* yield_stmt := 'yield' expr | 'yield' 'from' expr — only inside a
 * generator task (`-> yields T`). `yield e` stays a VELO_AST_YIELD node —
 * the backends lower it (slice 1: eager collect; lazy pull is the planned
 * next slice). Only `yield from e` desugars AT PARSE TIME (the f-string
 * precedent), to
 * `for <it> in e: yield <it>` — delegation then falls out of the general
 * for-over-generator mechanism (recursion included), and `yield from` over a
 * plain List works unchanged. */
static velo_ast_node_t *
parse_yield(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'yield' */
    if (!p->in_generator) {
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "'yield' is only valid inside a generator task "
                    "(`-> yields T`)");
    }
    if (p->in_defer) {
        /* DEC-568-10 (a): a defer body runs AT an exit edge -- after the
         * body ended, or from a `!` edge mid-expression -- so a yield there
         * would suspend an instance that has already left its body, and one
         * AST yield would be N resume points (one per inlined exit edge).
         * Total on every path, beside "'defer' inside a defer body". */
        return fail_at(p, VELO_ERROR_LANG_UNEXPECTED, t->line, t->col,
                       "'yield' inside a defer body is not supported (a "
                       "defer runs at an exit edge, after the generator's "
                       "body has ended)");
    }
    if (parser_accept(p, VELO_TOK_KW_FROM)) {
        velo_ast_node_t *iter = parse_expr(p);
        if (p->failed || !expect(p, VELO_TOK_NEWLINE,
                                 "a newline after "
                                 "yield from")) {
            velo_ast_free(iter);
            return NULL;
        }
        velo_ast_node_t *loop = new_node(p, VELO_AST_FOR, t->line, t->col);
        velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, t->line, t->col);
        velo_ast_node_t *itref = gen_ident(p, VELO_GEN_IT, t->line, t->col);
        if (loop == NULL || blk == NULL || itref == NULL) {
            velo_ast_free(iter);
            velo_ast_free(loop);
            velo_ast_free(blk);
            velo_ast_free(itref);
            return NULL;
        }
        velo_ast_node_t *app = gen_yield_stmt(p, itref, t->line, t->col);
        if (app == NULL) {
            velo_ast_free(iter);
            velo_ast_free(loop);
            velo_ast_free(blk);
            return NULL;
        }
        adopt(p, &blk->items, app);
        loop->text = VELO_GEN_IT;
        loop->text_len = (uint32_t)strlen(VELO_GEN_IT);
        loop->b = iter;
        loop->c = blk;
        return loop;
    }
    velo_ast_node_t *val = parse_expr(p);
    if (p->failed || !expect(p, VELO_TOK_NEWLINE, "a newline after yield")) {
        velo_ast_free(val);
        return NULL;
    }
    return gen_yield_stmt(p, val, t->line, t->col);
}

/* return_stmt := 'return' [expr] NEWLINE */
static velo_ast_node_t *
parse_return(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'return' */
    velo_ast_node_t *n = new_node(p, VELO_AST_RETURN, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    if (!check(p, VELO_TOK_NEWLINE)) {
        if (p->in_generator) {
            /* A generator's value is its collected yields; a valued return
             * would silently discard them (or worse, alias the list type).
             */
            velo_ast_free(n);
            return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                        "a generator returns its yields; use a bare "
                        "`return`");
        }
        /* `return @quote: <block>` — the BLOCK-statement form of a macro's
         * quotation (docs/macros-design.md DEC-MACRO-2/3): a `@macro` task's
         * whole body, and the one shape that cannot go through parse_expr
         * (its `:` opens an indented block, not an operator an expression
         * grammar has). Told apart from `return @quote(e)` (the ordinary
         * expression form, which DOES go through parse_expr/parse_primary
         * like every other `@` form) by the THIRD token: a colon means the
         * block form, anything else (an open paren, ordinarily) is left to
         * parse_expr. parse_meta_quote_block consumes the block's own
         * DEDENT, so there is no trailing NEWLINE to expect afterward — the
         * same shape parse_meta_if's block leaves the cursor in. */
        if (check(p, VELO_TOK_AT) && is_quote_ident(peek2(p)) &&
            peek_at(p, 2)->kind == VELO_TOK_COLON) {
            n->a = parse_meta_quote_block(p);
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            return n;
        }
        n->a = parse_expr(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    /* A bare return in a generator is EXHAUSTION (stop yielding) — an
     * ordinary value-less return; the drivers read it as end-of-stream. */
    if (!expect(p, VELO_TOK_NEWLINE, "a newline after return")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* `for`/`while` ... `else:` — the else block runs when the loop was not left
 * by a `break`. Desugared with a flag, no backend sees a new construct:
 *   { mut broke = False; <loop, each of ITS breaks = {broke = True; break}>;
 *     if not broke: <else block> }
 * A `break` of a NESTED loop is its own (skipped) unless it names this loop's
 * label; `continue`, `return` and a labeled break out of an outer loop leave
 * the else unrun by themselves. The flag is a minted name no source can
 * write (mangle.h). */
typedef struct loop_else_ctx {
    parser_t *p;
    const velo_ast_node_t *loop; /* the loop whose breaks are rewritten */
    const char *flag;
    uint32_t flag_len;
    bool top;    /* walking this loop's own statements (unlabeled breaks too) */
    bool failed; /* out of memory */
} loop_else_ctx_t;

static velo_ast_visit_t
loop_else_visit(velo_ast_node_t **slot, void *vctx)
{
    loop_else_ctx_t *c = vctx;
    velo_ast_node_t *n = *slot;
    if (n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) {
        if (n != c->loop && c->top && c->loop->label != NULL) {
            /* A nested loop: only a break naming our label is ours. */
            loop_else_ctx_t inner = *c;
            inner.top = false;
            (void)velo_ast_visit_slots(slot, loop_else_visit, &inner);
            c->failed = inner.failed;
            return VELO_AST_VISIT_SKIP;
        }
        if (n != c->loop && c->top) {
            return VELO_AST_VISIT_SKIP;
        }
    }
    if (n->kind != VELO_AST_BREAK || c->failed) {
        return VELO_AST_VISIT_DESCEND;
    }
    bool ours =
        n->text == NULL
            ? c->top
            : (c->loop->label != NULL && n->text_len == c->loop->label_len &&
               memcmp(n->text, c->loop->label, n->text_len) == 0);
    if (!ours) {
        return VELO_AST_VISIT_DESCEND;
    }
    parser_t *p = c->p;
    velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, n->line, n->col);
    velo_ast_node_t *asg = new_node(p, VELO_AST_ASSIGN, n->line, n->col);
    velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, n->line, n->col);
    velo_ast_node_t *tr = new_node(p, VELO_AST_BOOL, n->line, n->col);
    if (blk == NULL || asg == NULL || id == NULL || tr == NULL) {
        velo_ast_free(blk);
        velo_ast_free(asg);
        velo_ast_free(id);
        velo_ast_free(tr);
        c->failed = true;
        return VELO_AST_VISIT_STOP;
    }
    id->text = c->flag;
    id->text_len = c->flag_len;
    tr->flag = true;
    asg->op = VELO_TOK_ASSIGN;
    asg->a = id;
    asg->b = tr;
    adopt(p, &blk->items, asg);
    adopt(p, &blk->items, n);
    *slot = blk;
    return VELO_AST_VISIT_SKIP;
}

/* Wraps @p loop (taken over) when an `else:` clause follows, consuming it;
 * otherwise answers @p loop itself. NULL in, NULL out. */
static velo_ast_node_t *
wrap_loop_else(parser_t *p, velo_ast_node_t *loop)
{
    if (loop == NULL || !check(p, VELO_TOK_KW_ELSE)) {
        return loop;
    }
    const velo_token_t *et = parser_advance(p); /* 'else' */
    if (!expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(loop);
        return NULL;
    }
    velo_ast_node_t *else_blk = parse_block(p);
    if (p->failed) {
        velo_ast_free(loop);
        velo_ast_free(else_blk);
        return NULL;
    }
    uint32_t ln = loop->line;
    uint32_t col = loop->col;
    char nm[32];
    int nlen = snprintf(nm, sizeof nm, VELO_MANGLE_LOOP_ELSE_FLAG "%u",
                        p->unpack_seq++);
    const char *flag = p->program != NULL
                           ? velo_ast_own_text(p->program, nm, (size_t)nlen)
                           : NULL;
    velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, ln, col);
    velo_ast_node_t *let = new_node(p, VELO_AST_LET, ln, col);
    velo_ast_node_t *fls = new_node(p, VELO_AST_BOOL, ln, col);
    velo_ast_node_t *iff = new_node(p, VELO_AST_IF, et->line, et->col);
    velo_ast_node_t *neg = new_node(p, VELO_AST_UNARY, et->line, et->col);
    velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, et->line, et->col);
    if (flag == NULL || blk == NULL || let == NULL || fls == NULL ||
        iff == NULL || neg == NULL || id == NULL) {
        velo_ast_free(loop);
        velo_ast_free(else_blk);
        velo_ast_free(blk);
        velo_ast_free(let);
        velo_ast_free(fls);
        velo_ast_free(iff);
        velo_ast_free(neg);
        velo_ast_free(id);
        return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
    let->text = flag;
    let->text_len = (uint32_t)nlen;
    let->flag = true; /* mut */
    let->b = fls;
    id->text = flag;
    id->text_len = (uint32_t)nlen;
    neg->op = VELO_TOK_KW_NOT;
    neg->a = id;
    iff->a = neg;
    iff->b = else_blk;
    loop_else_ctx_t ctx = {p, loop, flag, (uint32_t)nlen, true, false};
    velo_ast_node_t *root = loop;
    (void)velo_ast_visit_slots(&root, loop_else_visit, &ctx);
    if (ctx.failed) {
        velo_ast_free(loop);
        velo_ast_free(blk);
        velo_ast_free(let);
        velo_ast_free(iff);
        return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
    }
    adopt(p, &blk->items, let);
    adopt(p, &blk->items, loop);
    adopt(p, &blk->items, iff);
    return p->failed ? NULL : blk;
}

static velo_ast_node_t *parse_loop_target_node(parser_t *p);

/* A parenthesized or bracketed loop target list, `(a, (b, c))` / `[a, b]`,
 * at the cursor: a TUPLE of IDENTs and nested lists. A parenthesized single
 * item, `(a)` / `((a, b))`, is grouping and yields that item; `[a]` stays a
 * one-element list. NULL on error. */
static velo_ast_node_t *
parse_loop_target_list(parser_t *p)
{
    const velo_token_t *open = parser_advance(p); /* '(' or '[' */
    velo_token_kind_t close =
        open->kind == VELO_TOK_LPAREN ? VELO_TOK_RPAREN : VELO_TOK_RBRACKET;
    velo_ast_node_t *t = new_node(p, VELO_AST_TUPLE, open->line, open->col);
    if (t == NULL) {
        return NULL;
    }
    do {
        if (!nest_enter(p)) {
            velo_ast_free(t);
            return NULL;
        }
        adopt(p, &t->items, parse_loop_target_node(p));
        nest_leave(p);
    } while (!p->failed && parser_accept(p, VELO_TOK_COMMA));
    if (p->failed ||
        !expect(p, close, close == VELO_TOK_RPAREN ? "')'" : "']'")) {
        velo_ast_free(t);
        return NULL;
    }
    if (close == VELO_TOK_RPAREN && t->items.count == 1) {
        velo_ast_node_t *only = t->items.items[0];
        t->items.items[0] = NULL;
        velo_ast_free(t);
        return only;
    }
    return t;
}

/* One loop target at the cursor: an IDENT, or a target list (a TUPLE).
 * NULL on error. */
static velo_ast_node_t *
parse_loop_target_node(parser_t *p)
{
    if (check(p, VELO_TOK_LPAREN) || check(p, VELO_TOK_LBRACKET)) {
        return parse_loop_target_list(p);
    }
    const velo_token_t *nm = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a loop variable")) {
        return NULL;
    }
    velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, nm->line, nm->col);
    if (id != NULL) {
        id->text = nm->lexeme;
        id->text_len = nm->length;
    }
    return id;
}

/* Binds the parsed loop target @p tgt (owned) to a loop-variable name
 * (*@p name / *@p len): an IDENT's own name, or for a target list a minted
 * name, the list queued on @p nested with it, to destructure at the top of
 * the body. false on error. */
static bool
bind_loop_target(parser_t *p, velo_ast_node_t *tgt, const char **name,
                 uint32_t *len, velo_ast_node_t *nested)
{
    if (tgt->kind == VELO_AST_IDENT) {
        *name = tgt->text;
        *len = tgt->text_len;
        velo_ast_free(tgt);
        return true;
    }
    char nm[32];
    int nlen =
        snprintf(nm, sizeof nm, VELO_MANGLE_UNPACK_TEMP "%u", p->unpack_seq++);
    *name = p->program != NULL ? velo_ast_own_text(p->program, nm, (size_t)nlen)
                               : NULL;
    *len = (uint32_t)nlen;
    velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, tgt->line, tgt->col);
    if (*name == NULL || id == NULL) {
        velo_ast_free(tgt);
        velo_ast_free(id);
        if (!p->failed) {
            fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        }
        return false;
    }
    id->text = *name;
    id->text_len = *len;
    /* the pair rides `nested` as (list, its minted name) */
    adopt(p, &nested->items, tgt);
    adopt(p, &nested->items, id);
    return !p->failed;
}

/* Appends target @p tgt (owned) to FOR @p n as an extra loop variable in
 * `items`. false on error. */
static bool
add_loop_target(parser_t *p, velo_ast_node_t *n, velo_ast_node_t *tgt,
                velo_ast_node_t *nested)
{
    velo_ast_node_t *ex = new_node(p, VELO_AST_IDENT, tgt->line, tgt->col);
    if (ex == NULL) {
        velo_ast_free(tgt);
        return false;
    }
    if (!bind_loop_target(p, tgt, &ex->text, &ex->text_len, nested)) {
        velo_ast_free(ex);
        return false;
    }
    adopt(p, &n->items, ex);
    return !p->failed;
}

/* The rest of a `for` after its targets: `[':' type] 'in' expr ['as'
 * IDENT] ':' block`. Owns @p n; NULL (freed) on error. */
static velo_ast_node_t *
parse_for_rest(parser_t *p, velo_ast_node_t *n)
{
    if (parser_accept(p, VELO_TOK_COLON)) {
        n->a = parse_type(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (!expect(p, VELO_TOK_KW_IN, "'in'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->b = parse_expr(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    /* `as name` — an optional loop label (DEC-63-1(b)): sits after
     * the iterable and before the colon, exactly where `with … as name`
     * already trains a reader to look. Zero lookahead: `as` never appears
     * here otherwise, so a bare `accept` is unambiguous. Compile-time-only,
     * like `d.cancel()`'s Domain name — not a value, no binding — so it rides
     * the borrowed `label`/`label_len` slice, not a sym-table entry. */
    if (parser_accept(p, VELO_TOK_KW_AS)) {
        const velo_token_t *lbl = cur(p);
        if (!expect(p, VELO_TOK_IDENT, "a loop label after 'as'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->label = lbl->lexeme;
        n->label_len = lbl->length;
    }
    if (!expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->c = parse_block(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* A loop variable is immutable (the checker refuses a write to a plain
 * one): the names of a nested target list @p list are refused the same way
 * here, before the destructuring that binds them joins @p body. false
 * (and the error) when @p body writes one. */
static bool
loop_targets_unwritten(parser_t *p, const velo_ast_node_t *body,
                       const velo_ast_node_t *list)
{
    for (size_t i = 0; i < list->items.count; i++) {
        const velo_ast_node_t *t = list->items.items[i];
        if (t->kind == VELO_AST_TUPLE) {
            if (!loop_targets_unwritten(p, body, t)) {
                return false;
            }
        } else if (velo_ast_subtree_writes_name(body, t->text, t->text_len)) {
            fail_at(p, VELO_ERROR_LANG_UNEXPECTED, t->line, t->col,
                    "cannot change the loop variable '%.*s' inside the loop; "
                    "it is immutable (re-bound each iteration)",
                    (int)t->text_len, t->text);
            return false;
        }
    }
    return true;
}

/* Destructure each nested loop target at the top of @p body: @p nested
 * holds (target list, minted name) pairs, moved out of it (in order) into
 * one `(a, b) = <name>` desugar each, so the body's own statements see the
 * names bound. */
static void
unpack_loop_targets(parser_t *p, velo_ast_node_t *body, velo_ast_node_t *nested)
{
    for (size_t i = 0; i + 1 < nested->items.count; i += 2) {
        if (!loop_targets_unwritten(p, body, nested->items.items[i])) {
            return;
        }
    }
    size_t k = 0;
    for (size_t i = 0; i + 1 < nested->items.count && !p->failed; i += 2) {
        velo_ast_node_t *list = nested->items.items[i];
        velo_ast_node_t *name = nested->items.items[i + 1];
        nested->items.items[i] = NULL;
        nested->items.items[i + 1] = NULL;
        velo_ast_node_t *blk = desugar_unpack(p, list, name);
        if (blk == NULL) {
            return;
        }
        adopt(p, &body->items, blk);
        if (p->failed) {
            return;
        }
        /* rotate the new block from the end to position k */
        velo_ast_node_t **it = body->items.items;
        size_t last = body->items.count - 1;
        memmove((void *)&it[k + 1], (const void *)&it[k],
                (last - k) * sizeof *it);
        it[k++] = blk;
    }
}

/* for_stmt := 'for' target [',' target]* [':' type] 'in' expr ['as' IDENT]
 * ':' block, target := IDENT | '(' targets ')' | '[' targets ']' — the
 * trailing `as IDENT` is an optional loop label. A nested target list binds
 * a minted loop variable that the body's first statement destructures
 * (`for i, (a, b) in xs` is `for i, <t> in xs:` then `(a, b) = <t>`), so the
 * checker and the backends see plain names. */
static velo_ast_node_t *
parse_for(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'for' */
    velo_ast_node_t *n = new_node(p, VELO_AST_FOR, t->line, t->col);
    velo_ast_node_t *nested = new_node(p, VELO_AST_TUPLE, t->line, t->col);
    if (n == NULL || nested == NULL) {
        velo_ast_free(n);
        velo_ast_free(nested);
        return NULL;
    }
    velo_ast_node_t *first = parse_loop_target_node(p);
    bool ok = first != NULL;
    if (ok && first->kind == VELO_AST_TUPLE && first->items.count >= 2 &&
        !check(p, VELO_TOK_COMMA)) {
        /* `for (a, b) in xs` is `for a, b in xs`: the one list's items are
         * the loop's targets, so a dict still binds key and value. */
        velo_ast_node_t **it = first->items.items;
        size_t cnt = first->items.count;
        velo_ast_node_t *t0 = it[0];
        it[0] = NULL;
        ok = bind_loop_target(p, t0, &n->text, &n->text_len, nested);
        for (size_t i = 1; ok && i < cnt; i++) {
            velo_ast_node_t *ti = it[i];
            it[i] = NULL;
            ok = add_loop_target(p, n, ti, nested);
        }
        velo_ast_free(first);
    } else if (ok) {
        ok = bind_loop_target(p, first, &n->text, &n->text_len, nested);
    }
    /* `for k, v in ...` — extra destructuring targets ride in `items` (a
     * free slot on FOR; `text` stays target 0, so every existing reader of
     * the loop-var name is untouched). No annotations — the CHECKER decides
     * what a multi-target loop means (a dict binds key+value; a
     * tuple-element sequence rewrites to per-position reads), because the
     * parser cannot see the iterable's type. */
    while (ok && parser_accept(p, VELO_TOK_COMMA)) {
        velo_ast_node_t *tgt = parse_loop_target_node(p);
        ok = tgt != NULL && add_loop_target(p, n, tgt, nested);
    }
    if (!ok || p->failed) {
        velo_ast_free(n);
        velo_ast_free(nested);
        return NULL;
    }
    if ((n->items.count > 0 || nested->items.count > 0) &&
        check(p, VELO_TOK_COLON)) {
        /* No per-target annotations in the destructuring form: the types
         * come from the iterable (dict key/value, tuple positions). */
        velo_ast_free(n);
        velo_ast_free(nested);
        return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                    "a destructuring loop target takes no annotation");
    }
    n = parse_for_rest(p, n);
    if (n != NULL) {
        unpack_loop_targets(p, n->c, nested);
    }
    velo_ast_free(nested);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* if_stmt := ('if'|'elif') expr ':' block ['elif' …]* ['else' ':' block].
 * `elif` recurses into n->c as a chained VELO_AST_IF; `else` puts a plain block
 * in n->c. Modelled on parse_for's colon→block shape. */
static velo_ast_node_t *
parse_if(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'if' or 'elif' */
    velo_ast_node_t *n = new_node(p, VELO_AST_IF, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    size_t wl0 = p->wl_count;
    if (t->kind == VELO_TOK_KW_ELIF) {
        p->eff_seen = false; /* refused by name below, whatever came before */
    }
    n->a = t->kind == VELO_TOK_KW_ELIF
               ? parse_expr(p)
               : parse_expr_or_walrus(p); /* condition */
    if (t->kind == VELO_TOK_KW_ELIF &&
        walrus_refuse_since(p, wl0, "an `elif` condition")) {
        velo_ast_free(n);
        return NULL;
    }
    if (p->failed || !expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->b = parse_block(p); /* then-block */
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    if (check(p, VELO_TOK_KW_ELIF)) {
        /* The else-arm nests: a ladder is as deep as it is long, and the
         * checker and both backends walk it recursively, so each
         * `elif` counts one level on the nesting budget. */
        if (!nest_enter_hint(p, "; an if/elif ladder counts one level per "
                                "elif")) {
            velo_ast_free(n);
            return NULL;
        }
        n->c = parse_if(p); /* chained elif */
        nest_leave(p);
    } else if (parser_accept(p, VELO_TOK_KW_ELSE)) {
        if (!expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->c = parse_block(p); /* else-block */
    }
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* meta_if := '@' ('if'|'elif') expr ':' block ['@elif' …]* ['@else' ':' block].
 *
 * The COMPILE-TIME conditional. Deliberately shaped exactly like `if` (this is
 * parse_if with an `@` before each keyword, and the same slots), because it
 * means the same thing — only sooner: the condition is folded by the meta layer
 * and the live arm's statements are spliced in where the `@if` stood. The dead
 * arm is never type-checked, which is what lets each arm assume its own types.
 *
 * `if`/`elif`/`else` are KEYWORDS, so `@if` lexes as AT + KW_IF — the `@` forms
 * that take an identifier (parse_meta_call) cannot reach it, and the two are
 * told apart by that second token, not by a lexer special case. */
static velo_ast_node_t *
parse_meta_if(parser_t *p)
{
    const velo_token_t *at = parser_advance(p); /* '@' */
    parser_advance(p);                          /* 'if' or 'elif' */
    velo_ast_node_t *n = new_node(p, VELO_AST_META_IF, at->line, at->col);
    if (n == NULL) {
        return NULL;
    }
    n->a = parse_expr(p); /* the compile-time condition */
    if (p->failed || !expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->b = parse_block(p); /* then-block */
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    if (check(p, VELO_TOK_AT) && peek2(p)->kind == VELO_TOK_KW_ELIF) {
        if (!nest_enter_hint(p, "; an @if/@elif ladder counts one level per "
                                "@elif")) {
            velo_ast_free(n);
            return NULL;
        }
        n->c = parse_meta_if(p); /* chained `@elif` */
        nest_leave(p);
    } else if (check(p, VELO_TOK_AT) && peek2(p)->kind == VELO_TOK_KW_ELSE) {
        parser_advance(p); /* '@' */
        parser_advance(p); /* 'else' */
        if (!expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        n->c = parse_block(p); /* `@else` block */
    }
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* meta_for := '@' 'for' IDENT 'in' '@fields' '(' type ')' ':' block.
 *
 * The COMPILE-TIME loop. Shaped like `for` (this is parse_for with an `@`,
 * minus the optional loop-variable type — the loop variable is a field NAME,
 * always a string), because it means the same thing, only sooner: the type
 * check enumerates the struct's fields and splices a clone of the body per
 * field, with `f` substituted by that field's name. The iterable is restricted
 * to a
 * `@fields(T)`; any other `@name(...)` parses here and the checker rejects it,
 * so the one message about what `@for` iterates lives in the checker with the
 * rest of the meta meaning.
 *
 * Told from `@if` by the second token being KW_FOR, the same way `@if` is told
 * from the identifier `@` forms — no lexer special case. */
static velo_ast_node_t *
parse_meta_for(parser_t *p)
{
    const velo_token_t *at = parser_advance(p); /* '@' */
    parser_advance(p);                          /* 'for' */
    velo_ast_node_t *n = new_node(p, VELO_AST_META_FOR, at->line, at->col);
    if (n == NULL) {
        return NULL;
    }
    const velo_token_t *var = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a loop variable")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = var->lexeme;
    n->text_len = var->length;
    if (!expect(p, VELO_TOK_KW_IN, "'in'")) {
        velo_ast_free(n);
        return NULL;
    }
    if (!check(p, VELO_TOK_AT)) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED,
             "'@for' iterates a '@fields(T)', got %s",
             velo_token_kind_name(cur(p)->kind));
        velo_ast_free(n);
        return NULL;
    }
    n->b = parse_meta_call(p); /* the `@fields(T)` iterable */
    if (p->failed || !expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->c = parse_block(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* Is @p tok the identifier "quote"? `quote` is not a keyword (macro system,
 * docs/macros-design.md DEC-MACRO-2: "add zero keywords and zero tokens") —
 * `@quote` is told apart from an ordinary `@name(...)` attribute the same way
 * `coop`/`parallel` are told from an identifier: a soft check on the lexeme of
 * the token AFTER '@', not a lexer token of its own. */
bool
is_quote_ident(const velo_token_t *tok)
{
    return tok->kind == VELO_TOK_IDENT && tok->length == 5 &&
           memcmp(tok->lexeme, "quote", 5) == 0;
}

/* meta_quote_block := '@' 'quote' ':' block — the BLOCK-statement form of a
 * macro's quotation (docs/macros-design.md DEC-MACRO-2/3): `return @quote:`
 * inside a `@macro` task's body holds the template a STATEMENT-position
 * invocation splices. Parsed exactly where `@if`/`@for` are — the other two
 * `@` forms that are statements — and told apart from them by the identifier
 * "quote" rather than a KW_IF/KW_FOR second token, because `quote` is not a
 * keyword. Never executed: the quoted statements are ordinary velo syntax,
 * held as a template until the type check's macro expander clones,
 * hygienically renames, and splices them (see VELO_AST_META_QUOTE, ast.h).
 *
 * Macro system S4 (docs/macros-design.md DEC-MACRO-6) adds a SECOND shape
 * this same grammar production can hold: an ITEM macro's quoted template is
 * one METHOD ('def name(...): ...'), not a statement list — an item macro's
 * output is a declaration, and `def` is the one keyword that already starts
 * a declaration inside an indented body (a struct's method list uses it).
 * Told apart by peeking past the mandatory NEWLINE+INDENT this shape always
 * opens with (a one-line suite is not offered here — only the ordinary
 * statement-quote shape supports it, via parse_block, below); stored in
 * `n->a` (never used by the ordinary shape, which stores its block in `n->b`
 * — see VELO_AST_META_QUOTE, ast.h), so the checker tells the two apart by
 * which of a/b is non-NULL, no new node field needed. */
static velo_ast_node_t *
parse_meta_quote_block(parser_t *p)
{
    const velo_token_t *at = parser_advance(p); /* '@' */
    parser_advance(p);                          /* 'quote' */
    velo_ast_node_t *n = new_node(p, VELO_AST_META_QUOTE, at->line, at->col);
    if (n == NULL) {
        return NULL;
    }
    n->flag = true; /* the block form (statement- or decl-shaped) */
    if (!expect(p, VELO_TOK_COLON, "':' after '@quote'")) {
        velo_ast_free(n);
        return NULL;
    }
    if (!check(p, VELO_TOK_NEWLINE)) {
        /* The one-line suite, unchanged: ordinary-statement shape only — a
         * one-line 'def' makes no sense (a method needs a body), so this
         * path never offers the decl shape. */
        n->b = parse_block(p);
        if (p->failed || n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (!expect(p, VELO_TOK_NEWLINE, "a newline before an indented block") ||
        !expect(p, VELO_TOK_INDENT, "an indented block")) {
        velo_ast_free(n);
        return NULL;
    }
    if (check(p, VELO_TOK_KW_DEF)) {
        n->a = parse_method(p);
        if (p->failed || n->a == NULL ||
            !expect(p, VELO_TOK_DEDENT, "a dedent ending '@quote'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, at->line, at->col);
    if (blk == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    n->b = parse_block_body(p, blk);
    if (p->failed || n->b == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* meta_quote_expr := '@' 'quote' '(' expr ')' — the EXPRESSION form of a
 * macro's quotation: `return @quote(<expr>)` inside a `@macro` task's body,
 * the template an EXPRESSION-position invocation replaces itself with. Parsed
 * in expression position (parse_primary), exactly where every other `@` form
 * is. */
velo_ast_node_t *
parse_meta_quote_expr(parser_t *p)
{
    const velo_token_t *at = parser_advance(p); /* '@' */
    parser_advance(p);                          /* 'quote' */
    velo_ast_node_t *n = new_node(p, VELO_AST_META_QUOTE, at->line, at->col);
    if (n == NULL) {
        return NULL;
    }
    n->flag = false; /* the expression form */
    if (!expect(p, VELO_TOK_LPAREN, "'(' after '@quote'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->a = parse_expr(p);
    if (p->failed || !expect(p, VELO_TOK_RPAREN, "')' closing '@quote(...)'")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* The walrus bindings recorded from @p base on, as assignment statements in
 * evaluation order. NULL and nothing detached on out of memory. */
static bool
walrus_detach(parser_t *p, size_t base, velo_ast_node_t ***out, size_t *nout)
{
    size_t n = p->wl_count - base;
    velo_ast_node_t **v =
        (velo_ast_node_t **)calloc(n, sizeof(velo_ast_node_t *));
    if (v == NULL) {
        fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        struct walrus_item *w = &p->wl[base + i];
        velo_ast_node_t *asg = new_node(p, VELO_AST_ASSIGN, w->line, w->col);
        velo_ast_node_t *id = new_node(p, VELO_AST_IDENT, w->line, w->col);
        if (asg == NULL || id == NULL) {
            velo_ast_free(asg);
            velo_ast_free(id);
            for (size_t j = 0; j < i; j++) {
                velo_ast_free(v[j]);
            }
            free((void *)v);
            return false;
        }
        id->text = w->name;
        id->text_len = w->name_len;
        asg->op = VELO_TOK_ASSIGN;
        asg->a = id;
        asg->b = w->value;
        v[i] = asg;
    }
    p->wl_count = base; /* the values now belong to the assignments */
    *out = v;
    *nout = n;
    return true;
}

/* Rebuild the body of the WHILE @p n whose condition held walrus bindings
 * (@p pre, taken over): `while True:` + bindings + `if not cond: break` +
 * the user's body. A trailing `else:` is refused (its flag would count the
 * synthetic break). False after failing; @p pre is freed either way. */
static bool
walrus_rewrite_while(parser_t *p, velo_ast_node_t *n, velo_ast_node_t **pre,
                     size_t npre)
{
    velo_ast_node_t *cond = n->a;
    velo_ast_node_t *body = n->b;
    velo_ast_node_t *tr = new_node(p, VELO_AST_BOOL, cond->line, cond->col);
    velo_ast_node_t *nb = new_node(p, VELO_AST_BLOCK, body->line, body->col);
    velo_ast_node_t *iff = new_node(p, VELO_AST_IF, cond->line, cond->col);
    velo_ast_node_t *neg = new_node(p, VELO_AST_UNARY, cond->line, cond->col);
    velo_ast_node_t *brk = new_node(p, VELO_AST_BREAK, cond->line, cond->col);
    velo_ast_node_t *bb = new_node(p, VELO_AST_BLOCK, cond->line, cond->col);
    bool bad = tr == NULL || nb == NULL || iff == NULL || neg == NULL ||
               brk == NULL || bb == NULL;
    if (!bad && check(p, VELO_TOK_KW_ELSE)) {
        fail(p, VELO_ERROR_LANG_SYNTAX,
             "a `while` whose condition holds a walrus `:=` takes no `else:`");
        bad = true;
    }
    if (bad) {
        velo_ast_free(tr);
        velo_ast_free(nb);
        velo_ast_free(iff);
        velo_ast_free(neg);
        velo_ast_free(brk);
        velo_ast_free(bb);
        for (size_t i = 0; i < npre; i++) {
            velo_ast_free(pre[i]);
        }
        free((void *)pre);
        return false;
    }
    tr->flag = true;
    neg->op = VELO_TOK_KW_NOT;
    neg->a = cond;
    adopt(p, &bb->items, brk);
    iff->a = neg;
    iff->b = bb;
    for (size_t i = 0; i < npre; i++) {
        adopt(p, &nb->items, pre[i]);
    }
    free((void *)pre);
    adopt(p, &nb->items, iff);
    for (size_t i = 0; i < body->items.count; i++) {
        adopt(p, &nb->items, body->items.items[i]);
    }
    body->items.count = 0;
    velo_ast_free(body);
    n->a = tr;
    n->b = nb;
    return !p->failed;
}

/* while_stmt := 'while' expr ['as' IDENT] ':' block — the trailing
 * `as IDENT` is an optional loop label, see parse_for. */
static velo_ast_node_t *
parse_while(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'while' */
    velo_ast_node_t *n = new_node(p, VELO_AST_WHILE, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    size_t wl0 = p->wl_count;
    n->a = parse_expr_or_walrus(p); /* condition */
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    /* A walrus in the condition runs on EVERY test: the loop becomes
     *   while True: <bindings>; if not <cond>: break; <body>
     * (`continue` re-enters at the bindings, a `break` skips nothing). */
    velo_ast_node_t **pre = NULL;
    size_t npre = 0;
    if (p->wl_count > wl0 && !walrus_detach(p, wl0, &pre, &npre)) {
        velo_ast_free(n);
        return NULL;
    }
    if (parser_accept(p, VELO_TOK_KW_AS)) {
        const velo_token_t *lbl = cur(p);
        if (!expect(p, VELO_TOK_IDENT, "a loop label after 'as'")) {
            velo_ast_free(n);
            goto fail_pre;
        }
        n->label = lbl->lexeme;
        n->label_len = lbl->length;
    }
    if (!expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(n);
        goto fail_pre;
    }
    n->b = parse_block(p); /* body */
    if (p->failed) {
        velo_ast_free(n);
        goto fail_pre;
    }
    if (npre > 0 && !walrus_rewrite_while(p, n, pre, npre)) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
fail_pre:
    for (size_t i = 0; i < npre; i++) {
        velo_ast_free(pre[i]);
    }
    free((void *)pre);
    return NULL;
}

/* Is the statement at the cursor the removed `sleep <duration>` form: the
 * name `sleep` followed, on its line, by an operand rather than by what an
 * expression statement or an assignment continues with? */
static bool
removed_sleep_statement(const parser_t *p)
{
    if (!check_ident_kw(p, "sleep")) {
        return false;
    }
    const velo_token_t *next = peek_at(p, 1);
    if (next->line != cur(p)->line) {
        return false;
    }
    switch (next->kind) {
    case VELO_TOK_INT:
    case VELO_TOK_FLOAT:
    case VELO_TOK_DURATION:
    case VELO_TOK_SIZE:
        return true;
    case VELO_TOK_IDENT: /* `is` lexes as one: `sleep is x` is no sleep */
        return next->length != 2 || memcmp(next->lexeme, "is", 2) != 0;
    default:
        return false;
    }
}

/* True if the current token is an identifier with lexeme @p kw. */
bool
check_ident_kw(const parser_t *p, const char *kw)
{
    const velo_token_t *t = cur(p);
    return t->kind == VELO_TOK_IDENT && t->length == strlen(kw) &&
           memcmp(t->lexeme, kw, t->length) == 0;
}

/* `with <coll>.transaction():` — the shared-collection transaction block
 * (@p call is the parsed `<coll>.transaction()`, owned here): a TRANSACTION
 * node whose a is <coll> and b the body. The checker types <coll>. */
static velo_ast_node_t *
parse_transaction(parser_t *p, const velo_token_t *with_tok,
                  velo_ast_node_t *call)
{
    if (call->items.count != 0) {
        velo_ast_free(call);
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "transaction() takes no arguments");
    }
    if (!expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(call);
        return NULL;
    }
    velo_ast_node_t *n =
        new_node(p, VELO_AST_TRANSACTION, with_tok->line, with_tok->col);
    if (n == NULL) {
        velo_ast_free(call);
        return NULL;
    }
    n->a = call->a->a; /* the collection; the call shell is freed */
    call->a->a = NULL;
    velo_ast_free(call);
    n->b = parse_block(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* One `<name> = <resource>; defer: close(<name>)` pair of a `with` block,
 * appended to @p blk. Takes ownership of @p resource (freed on failure).
 * The close-defer arms right after its own let, so LIFO closes the items in
 * reverse order of opening (Python's `with a as x, b as y:`). */
static bool
with_file_item(parser_t *p, velo_ast_node_t *blk, velo_ast_node_t *resource,
               const velo_token_t *name)
{
    uint32_t ln = resource->line;
    uint32_t col = resource->col;
    velo_ast_node_t *let = new_node(p, VELO_AST_LET, ln, col);
    velo_ast_node_t *callee = new_node(p, VELO_AST_IDENT, ln, col);
    velo_ast_node_t *arg = new_node(p, VELO_AST_IDENT, ln, col);
    velo_ast_node_t *call = new_node(p, VELO_AST_CALL, ln, col);
    velo_ast_node_t *close_stmt = new_node(p, VELO_AST_EXPR_STMT, ln, col);
    velo_ast_node_t *dbody = new_node(p, VELO_AST_BLOCK, ln, col);
    velo_ast_node_t *def = new_node(p, VELO_AST_DEFER, ln, col);
    if (let == NULL || callee == NULL || arg == NULL || call == NULL ||
        close_stmt == NULL || dbody == NULL || def == NULL) {
        velo_ast_free(resource);
        velo_ast_free(let);
        velo_ast_free(callee);
        velo_ast_free(arg);
        velo_ast_free(call);
        velo_ast_free(close_stmt);
        velo_ast_free(dbody);
        velo_ast_free(def);
        return false;
    }
    let->text = name->lexeme;
    let->text_len = name->length;
    let->b = resource; /* init */
    callee->text = "close";
    callee->text_len = 5;
    velo_ast_pin_builtin_callee(callee); /* a user `close` must not capture */
    arg->text = name->lexeme;
    arg->text_len = name->length;
    call->a = callee;
    adopt(p, &call->items, arg);
    close_stmt->a = call;
    adopt(p, &dbody->items, close_stmt);
    def->b = dbody;    /* defer: close(name) */
    def->flag = false; /* plain defer: every exit, error edges included */
    adopt(p, &blk->items, let);
    adopt(p, &blk->items, def);
    return !p->failed;
}

/* `with <resource> as <name> [, <resource> as <name>]...:` — the file
 * context manager. Desugars to `{ <name> = <resource>; defer:
 * close(<name>); ...; <body spliced> }` — one block-defer scope; see the
 * body comment for the ordering contract. */
static velo_ast_node_t *
parse_with_file(parser_t *p, const velo_token_t *with_tok)
{
    uint32_t ln = with_tok->line;
    uint32_t col = with_tok->col;
    velo_ast_node_t *blk = new_node(p, VELO_AST_BLOCK, ln, col);
    if (blk == NULL) {
        return NULL;
    }
    for (bool first = true;; first = false) {
        velo_ast_node_t *resource = parse_expr(p); /* e.g. open(path) */
        if (p->failed) {
            velo_ast_free(resource);
            velo_ast_free(blk);
            return NULL;
        }
        if (first && check(p, VELO_TOK_COLON) &&
            resource->kind == VELO_AST_CALL && resource->a != NULL &&
            resource->a->kind == VELO_AST_ATTR && resource->a->text_len == 11 &&
            memcmp(resource->a->text, "transaction", 11) == 0) {
            velo_ast_free(blk);
            return parse_transaction(p, with_tok, resource);
        }
        if (!expect(p, VELO_TOK_KW_AS, "'as'")) {
            velo_ast_free(resource);
            velo_ast_free(blk);
            return NULL;
        }
        const velo_token_t *name = cur(p); /* the resource variable name */
        if (!expect(p, VELO_TOK_IDENT, "a resource variable name")) {
            velo_ast_free(resource);
            velo_ast_free(blk);
            return NULL;
        }
        if (!with_file_item(p, blk, resource, name)) {
            velo_ast_free(blk);
            return NULL;
        }
        if (!check(p, VELO_TOK_COMMA)) {
            break;
        }
        parser_advance(p); /* ',' */
    }
    if (!expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(blk);
        return NULL;
    }
    velo_ast_node_t *body = parse_block(p);
    if (p->failed) {
        velo_ast_free(blk);
        velo_ast_free(body);
        return NULL;
    }
    /* The BLOCK-DEFER desugar: each close-defer arms right after its own
     * let, so LIFO runs it AFTER every user cleanup armed inside the body
     * (the handle outlives them). The body's statements are SPLICED, not
     * nested: the whole with is ONE defer scope, so an error exit
     * (`fail`/`!`) through it runs the closes via the ordinary defer
     * edges — the eu-edge residue dies by construction. */
    for (size_t i = 0; i < body->items.count; i++) {
        adopt(p, &blk->items, body->items.items[i]);
        if (p->failed) {
            /* adopt freed THIS child on OOM; disown only the moved ones
             * so the shell's free releases the remainder (leak-free). */
            memmove((void *)body->items.items,
                    (const void *)(body->items.items + i + 1),
                    (body->items.count - i - 1) * sizeof(velo_ast_node_t *));
            body->items.count -= i + 1;
            velo_ast_free(body);
            velo_ast_free(blk);
            return NULL;
        }
    }
    body->items.count = 0;
    velo_ast_free(body);
    return blk;
}

/* with_stmt := 'with' 'Domain' '(' [duration] {',' ('isolate' | 'memory' |
 *              'session') '=' expr} ')' 'as' IDENT ':' block  (keywords in any
 * order, each at most once; the first takes no ',' without a duration) (the
 * optional duration bounds how long the block WAITS FOR ITS CHILDREN — its join
 * and any `await` inside it, not the owner's own `sleep`. On expiry the block
 * cancels its outstanding children and then joins them, so it bounds the WORK,
 * never the scope);
 *   ('Domain' is a soft keyword — the only domain factory in phase 3);
 *   (`isolate=<expr>` is the containment mode: a faulting child is
 *   counted, never latched — no sibling cancel, no re-raise at the join.
 *   `isolate` is a CONTEXTUAL word, recognised only right here — as `'('`'s
 *   first token when immediately followed by `=`, or right after the
 *   deadline's `,` — so it stays an ordinary identifier everywhere else,
 *   same footing as `priority` in a spawn clause. The value is parsed as an
 *   ordinary expression (so a non-literal still PARSES — DEC-CF-2 makes it a
 *   TYPE-CHECK diagnostic, not a parse error) and held in `n->c`; the
 *   checker requires it to be a VELO_AST_BOOL literal and, once validated,
 *   copies its value onto `n->flag`, which is what both backends read);
 *   otherwise `with <resource> as <name>:` — a File context manager. */
static velo_ast_node_t *
parse_with(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'with' */
    /* `with <resource> as x:` — a File context manager (auto-close). */
    if (!check_ident_kw(p, "Domain")) {
        return parse_with_file(p, t);
    }
    velo_ast_node_t *n = new_node(p, VELO_AST_WITH, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    parser_advance(p); /* 'Domain' */
    const velo_token_t *name;
    if (!expect(p, VELO_TOK_LPAREN, "'('")) {
        velo_ast_free(n);
        return NULL;
    }
    /* `Domain(50ms)` — an optional SCOPE DEADLINE. The parens were required and
     * required-empty, so filling them is the whole grammar change. Held in `a`
     * (the WITH node uses `text` for the name and `b` for the block); NULL is
     * an unbounded Domain, exactly as before.
     *
     * A DURATION rather than a bare int, so the unit is on the page — `sleep`
     * already spells it that way, and a bare `Domain(50)` would read as a
     * count. */
    if (!check(p, VELO_TOK_RPAREN)) {
        bool keyword =
            (check_ident_kw(p, "isolate") || check_ident_kw(p, "memory") ||
             check_ident_kw(p, "session")) &&
            peek2(p)->kind == VELO_TOK_ASSIGN;
        bool more = true;
        if (!keyword) {
            n->a = parse_expr(p);
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            more = parser_accept(p, VELO_TOK_COMMA);
        }
        /* `isolate=<expr>`, `memory=<expr>` and `session=<expr>`, in any
         * order after the deadline: `memory` and `session` are contextual
         * too, so they stay ordinary identifiers everywhere else. The memory
         * budget and the session ride in `items` (ast.h's VELO_AST_WITH). */
        while (more) {
            bool is_memory = check_ident_kw(p, "memory");
            bool is_session = check_ident_kw(p, "session");
            if (!is_memory && !is_session && !check_ident_kw(p, "isolate")) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "expected 'isolate', 'memory' or 'session' "
                            "after ','");
            }
            /* A second `memory=` is kept for the checker to refuse. */
            if (!is_memory && !is_session && n->c != NULL) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "Domain takes one 'isolate='");
            }
            if (is_session && velo_ast_with_session(n) != NULL) {
                velo_ast_free(n);
                return fail(p, VELO_ERROR_LANG_UNEXPECTED,
                            "Domain takes one 'session='");
            }
            const velo_token_t *kw = parser_advance(p);
            if (!expect(p, VELO_TOK_ASSIGN, "'='")) {
                velo_ast_free(n);
                return NULL;
            }
            velo_ast_node_t *v = parse_expr(p);
            if (p->failed) {
                velo_ast_free(n);
                return NULL;
            }
            if (is_session) {
                /* A KWARG, so a walker over the items tells it from a
                 * `memory=` value and still walks its expression. */
                velo_ast_node_t *kv =
                    new_node(p, VELO_AST_KWARG, kw->line, kw->col);
                if (kv == NULL) {
                    velo_ast_free(v);
                    velo_ast_free(n);
                    return NULL;
                }
                kv->text = kw->lexeme;
                kv->text_len = kw->length;
                kv->a = v;
                v = kv;
            }
            if (!is_memory && !is_session) {
                n->c = v;
            } else if (!list_append(&n->items, v)) {
                velo_ast_free(v);
                velo_ast_free(n);
                return fail(p, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            }
            more = parser_accept(p, VELO_TOK_COMMA);
        }
    }
    if (!expect(p, VELO_TOK_RPAREN, "')'") ||
        !expect(p, VELO_TOK_KW_AS, "'as'")) {
        velo_ast_free(n);
        return NULL;
    }
    name = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a domain variable name") ||
        !expect(p, VELO_TOK_COLON, "':'")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = name->lexeme;
    n->text_len = name->length;
    n->b = parse_block(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* spawn_expr := 'spawn' call 'inside' IDENT ['priority' expr]
 * future. A bare `spawn f() inside d` statement is this wrapped in an EXPR_STMT
 * (see parse_simple_stmt), and `a = spawn f() inside d` binds the future.
 * 'inside' is a keyword, so parse_expr stops before it. */
velo_ast_node_t *
parse_spawn_expr(parser_t *p)
{
    const velo_token_t *t = parser_advance(p); /* 'spawn' */
    velo_ast_node_t *n = new_node(p, VELO_AST_SPAWN, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    n->a = parse_expr(p);
    if (p->failed) {
        velo_ast_free(n);
        return NULL;
    }
    if (n->a->kind != VELO_AST_CALL) {
        fail(p, VELO_ERROR_LANG_UNEXPECTED, "spawn requires a function call");
        velo_ast_free(n);
        return NULL;
    }
    if (!expect(p, VELO_TOK_KW_INSIDE, "'inside'")) {
        velo_ast_free(n);
        return NULL;
    }
    const velo_token_t *dom = cur(p);
    if (!expect(p, VELO_TOK_IDENT, "a domain name")) {
        velo_ast_free(n);
        return NULL;
    }
    n->text = dom->lexeme;
    n->text_len = dom->length;
    /* An optional `priority <expr>` overriding the callee's `@priority` for
     * THIS spawn. A contextual keyword, not a reserved word: `priority` stays
     * a usable identifier everywhere (including as a variable holding the band
     * this very clause takes), because it is only recognised here, where a
     * statement would otherwise have ended. */
    if (check_ident_kw(p, "priority")) {
        parser_advance(p);
        n->b = parse_expr(p);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}

/* Does the token after an identifier `assert` make it an ordinary name
 * (an assignment target, a member, an index, a bare expression) rather than
 * the start of an `assert` statement? */
static bool
assert_names_a_value(velo_token_kind_t next)
{
    return next == VELO_TOK_ASSIGN || next == VELO_TOK_COLON ||
           next == VELO_TOK_NEWLINE || next == VELO_TOK_COMMA ||
           next == VELO_TOK_DOT || next == VELO_TOK_LBRACKET ||
           (next >= VELO_TOK_PLUSEQ && next <= VELO_TOK_SHREQ);
}

/* stmt := return | for | if | while | with | select | simple_stmt
 * NEWLINE (a bare `spawn …` is a simple_stmt: a spawn-expression for effect).
 */
static velo_ast_node_t *
parse_stmt_core(parser_t *p)
{
    /* `@if` — the compile-time conditional. The only `@` form that is a
     * STATEMENT: an attribute decorates a declaration and an action stands at
     * the top level, so a bare `@name(…)` here is still not a statement. */
    if (check(p, VELO_TOK_AT) && peek2(p)->kind == VELO_TOK_KW_IF) {
        return parse_meta_if(p);
    }
    /* `@for f in @fields(T):` — the compile-time loop, the other `@` statement.
     * Told from `@if` by its second token, KW_FOR, the same way. */
    if (check(p, VELO_TOK_AT) && peek2(p)->kind == VELO_TOK_KW_FOR) {
        return parse_meta_for(p);
    }
    /* `@quote:` — a macro's quoted BLOCK (docs/macros-design.md DEC-MACRO-2).
     * Told from `@if`/`@for` by its second token being the identifier
     * "quote" rather than a keyword — `quote` is not one. */
    if (check(p, VELO_TOK_AT) && is_quote_ident(peek2(p))) {
        return parse_meta_quote_block(p);
    }
    if (check(p, VELO_TOK_KW_WITH)) {
        return parse_with(p);
    }
    if (check(p, VELO_TOK_KW_SELECT)) {
        return parse_select(p);
    }
    if (check(p, VELO_TOK_KW_RETURN)) {
        return parse_return(p);
    }
    if (check(p, VELO_TOK_KW_YIELD)) {
        return parse_yield(p);
    }
    if (check(p, VELO_TOK_KW_FAIL)) {
        /* `fail <expr>` — return an error value from a fallible task
         * (docs/lang/error-model.md). */
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_FAIL, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->a = parse_expr(p);
        if (p->failed ||
            !expect(p, VELO_TOK_NEWLINE, "a newline after the statement")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_DEFER) || check(p, VELO_TOK_KW_ERRDEFER)) {
        /* `defer:` / `errdefer:` — a block run at the ENCLOSING BLOCK's
         * exits (errdefer: only on the error-propagation exits). Any block
         * depth: at a task body's top
         * level the block exit IS the task exit, so a top-level defer keeps
         * byte-identical semantics. Arming is LEXICAL (Zig, not Go): a
         * defer in a loop body arms per iteration's block and runs at that
         * iteration's exit. A defer at a defer body's OWN top level is
         * refused by the checker over the expanded body (hand-written and
         * macro-spliced alike); one in a nested block of the
         * body arms and runs at that block's exit and is legal. */
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_DEFER, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        n->flag = t->kind == VELO_TOK_KW_ERRDEFER;
        if (!expect(p, VELO_TOK_COLON, "':'")) {
            velo_ast_free(n);
            return NULL;
        }
        bool outer_in_defer = p->in_defer;
        p->in_defer = true;
        n->b = parse_block(p);
        p->in_defer = outer_in_defer;
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    /* `assert`: a soft keyword, desugared in parse_assert so neither backend
     * sees a new statement. */
    if (check(p, VELO_TOK_IDENT) && cur(p)->length == 6 &&
        memcmp(cur(p)->lexeme, "assert", 6) == 0 &&
        !assert_names_a_value(peek2(p)->kind)) {
        return parse_assert(p);
    }
    /* `coop for` / `coop while`: a COOPERATIVE loop that yields to the
     * scheduler after a tick budget and resumes at the same iteration. `coop`
     * is a soft (contextual) keyword — only special immediately before
     * `for`/`while`, so it needs no lexer token (and no veloscan mirroring).
     * The loop node is the ordinary FOR/WHILE with `flag` set. */
    if (check(p, VELO_TOK_IDENT) && cur(p)->length == 4 &&
        memcmp(cur(p)->lexeme, "coop", 4) == 0 &&
        (peek2(p)->kind == VELO_TOK_KW_FOR ||
         peek2(p)->kind == VELO_TOK_KW_WHILE)) {
        parser_advance(p); /* consume `coop` */
        velo_ast_node_t *loop =
            check(p, VELO_TOK_KW_FOR) ? parse_for(p) : parse_while(p);
        if (loop != NULL) {
            loop->flag = true; /* mark the loop cooperative */
        }
        return loop;
    }
    /* `parallel for` / `parallel while` with NO result binding —
     * the BARE statement form. Slice 1 accepted this as the whole surface;
     * slice 2a (docs/parallel-for.md §10.1) requires a binding
     * (`out [: T] = parallel for …`, recognized earlier — in parse_let and
     * the plain-assign arm of parse_simple_stmt — before an assignment target
     * is even known to exist), and rejects the bare form it produces here
     * with a friendly checker diagnostic rather than a parse error, so this
     * branch is UNCHANGED: it still just marks the loop parallel with no
     * result fields set. Like `coop`, `parallel` is a soft (contextual)
     * keyword — only special immediately before `for`/`while`, so it needs no
     * lexer token or veloscan mirroring. It sets an ORTHOGONAL marker
     * (`is_parallel`, not `flag`), and because this branch and the `coop`
     * branch above each consume their keyword only when a loop follows,
     * `coop` and `parallel` are mutually exclusive by construction (§DEC-79-1,
     * DEC-79-11). See docs/parallel-for.md. */
    if (parallel_loop_follows(p)) {
        parser_advance(p); /* consume `parallel` */
        velo_ast_node_t *loop =
            check(p, VELO_TOK_KW_FOR) ? parse_for(p) : parse_while(p);
        if (loop != NULL) {
            loop->is_parallel = true; /* mark the loop parallel */
        }
        return loop;
    }
    if (check(p, VELO_TOK_KW_FOR)) {
        return wrap_loop_else(p, parse_for(p));
    }
    if (check(p, VELO_TOK_KW_IF)) {
        return parse_if(p);
    }
    if (check(p, VELO_TOK_KW_WHILE)) {
        return wrap_loop_else(p, parse_while(p));
    }
    if (check(p, VELO_TOK_KW_MATCH)) {
        return parse_match(p);
    }
    if (check(p, VELO_TOK_KW_PASS)) {
        /* `pass`: a statement that does nothing, on purpose. There is no empty
         * block in the language, so this is how a branch is left deliberately
         * empty — and having it is what lets the checker call a bare literal
         * statement dead without ambiguity. */
        const velo_token_t *t = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_PASS, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        if (!expect(p, VELO_TOK_NEWLINE, "a newline after 'pass'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_BREAK) || check(p, VELO_TOK_KW_CONTINUE)) {
        /* `break` / `continue` [IDENT] — an optional trailing loop-label
         * target, like the Domain name of `spawn ... inside d`: a
         * compile-time-only name in `text`, not an expression. `NEWLINE` vs
         * `IDENT` is a one-token decision right after the keyword, and
         * nothing else can legally follow either keyword, so this needs no
         * lookahead. The checker rejects a bare (unlabeled) one outside a
         * loop, and a labeled one that names no enclosing loop. */
        const velo_token_t *t = parser_advance(p);
        velo_ast_kind_t kind =
            t->kind == VELO_TOK_KW_BREAK ? VELO_AST_BREAK : VELO_AST_CONTINUE;
        velo_ast_node_t *n = new_node(p, kind, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        if (check(p, VELO_TOK_IDENT)) {
            const velo_token_t *lbl = parser_advance(p);
            n->text = lbl->lexeme;
            n->text_len = lbl->length;
        }
        if (!expect(p, VELO_TOK_NEWLINE,
                    "a newline after 'break' / 'continue'")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (removed_sleep_statement(p)) {
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "the `sleep <duration>` statement was removed: `import "
                    "time`, then `time.sleep(<duration>)`");
    }
    if (check_ident_kw(p, "cancel") && peek_at(p, 1)->kind == VELO_TOK_IDENT &&
        peek_at(p, 1)->line == cur(p)->line) {
        const velo_token_t *nm = peek_at(p, 1);
        return fail(p, VELO_ERROR_LANG_SYNTAX,
                    "the `cancel <domain>` statement was removed: write "
                    "`%.*s.cancel()`",
                    (int)nm->length, nm->lexeme);
    }
    if (check(p, VELO_TOK_KW_DEL)) {
        /* `del <target>[, <target>…]`: a = the first target, items = any
         * further ones. The parser takes any expression; the checker admits
         * exactly one `d[k]` on a Dict and refuses every other shape by
         * name. */
        const velo_token_t *kw = parser_advance(p);
        velo_ast_node_t *n = new_node(p, VELO_AST_DEL, kw->line, kw->col);
        if (n == NULL) {
            return NULL;
        }
        n->a = parse_expr(p);
        while (!p->failed && parser_accept(p, VELO_TOK_COMMA)) {
            adopt(p, &n->items, parse_expr(p));
        }
        if (p->failed ||
            !expect(p, VELO_TOK_NEWLINE, "a newline after the statement")) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (check(p, VELO_TOK_KW_TRY) || check(p, VELO_TOK_KW_EXCEPT) ||
        check(p, VELO_TOK_KW_FINALLY)) {
        /* REMOVED (docs/lang/error-model.md, slice 4): errors are values.
         * The keywords stay lexed so the diagnostic can say what replaced
         * them instead of a bare "unexpected token". The AST kind is gone
         * too — the file-`with` desugar mints a block DEFER. */
        return fail(p, VELO_ERROR_LANG_UNEXPECTED, "%s",
                    VELO_PARSER_REMOVED_TRY_MSG);
    }
    if (check(p, VELO_TOK_KW_RAISE)) {
        return fail(p, VELO_ERROR_LANG_UNEXPECTED, "%s",
                    VELO_PARSER_REMOVED_RAISE_MSG);
    }
    velo_ast_node_t *n = parse_simple_stmt(p);
    if (p->failed) {
        velo_ast_free(
            n); /* NULL on failure; frees a partial node defensively */
        return NULL;
    }
    /* a `parallel for`/`parallel while` RESULT BINDING
     * (`out [: T] = parallel for …`) is a COMPOUND statement smuggled through
     * parse_simple_stmt's LET/plain-assign paths (parse_let, and the
     * plain-assign arm of parse_simple_stmt) — by the time it returns here,
     * its block has already consumed its own terminator (parse_block's
     * indented DEDENT, or a one-line suite's own NEWLINE via its recursive
     * parse_stmt), exactly like every OTHER compound statement this function
     * dispatches straight to its own parser for (`if`/`for`/`while`/…, above).
     * Demanding one more NEWLINE here would look one token too far, onto the
     * FOLLOWING statement. */
    if (n != NULL && (n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE)) {
        return n;
    }
    if (!expect(p, VELO_TOK_NEWLINE, "a newline after the statement")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* True if the current token opens a COMPOUND statement (one with its own
 * block). A one-line suite body is restricted to a SIMPLE statement, so a
 * nested compound after the colon (`if x: while y: …`) is rejected rather than
 * parsed into a dangling-else ambiguity — the same rule Python applies. */
static bool
stmt_starts_block(parser_t *p)
{
    if (check(p, VELO_TOK_AT)) { /* @if / @for */
        return peek2(p)->kind == VELO_TOK_KW_IF ||
               peek2(p)->kind == VELO_TOK_KW_FOR;
    }
    switch (cur(p)->kind) {
    case VELO_TOK_KW_WITH:
    case VELO_TOK_KW_SELECT:
    case VELO_TOK_KW_FOR:
    case VELO_TOK_KW_IF:
    case VELO_TOK_KW_WHILE:
    case VELO_TOK_KW_MATCH:
    case VELO_TOK_KW_TRY:
        return true;
    default:
        /* a call (`time.sleep(d)`) is a SIMPLE statement (no colon, no
         * block), so it is a valid one-line body — not listed here. */
        return false;
    }
}

/* A statement. The walrus bindings its expressions made are appended to
 * @p into (the enclosing block's items) as plain assignments, so they run just
 * before the statement and stay in the same block. The caller adopts the
 * returned statement after them. Afterwards the enclosing statement sees
 * "something ran" (eff_seen): a body that was parsed counts as an effect for a
 * header part that follows it (a `match` guard, a `select` arm). */
static velo_ast_node_t *
parse_stmt(parser_t *p, velo_ast_list_t *into)
{
    size_t base = p->wl_count;
    size_t reads0 = p->nreads;
    p->eff_seen = false;
    velo_ast_node_t *s = parse_stmt_core(p);
    p->nreads = reads0;
    p->eff_seen = true;
    if (p->failed || s == NULL || p->wl_count == base) {
        return s;
    }
    velo_ast_node_t **pre = NULL;
    size_t npre = 0;
    if (!walrus_detach(p, base, &pre, &npre)) {
        velo_ast_free(s);
        return NULL;
    }
    for (size_t i = 0; i < npre; i++) {
        adopt(p, into, pre[i]);
    }
    free((void *)pre);
    if (p->failed) {
        velo_ast_free(s);
        return NULL;
    }
    return s;
}

/* The body of an indented block once its NEWLINE+INDENT have already been
 * consumed: a sequence of statements until DEDENT, adopted onto @p n (already
 * a VELO_AST_BLOCK). Factored out of parse_block's indented arm so macro
 * system S4's parse_meta_quote_block can share it: an item macro's `@quote:`
 * peeks past the same mandatory NEWLINE+INDENT to tell an ordinary statement
 * quote apart from its own decl-shaped quote (docs/macros-design.md
 * DEC-MACRO-6), and needs the SAME per-statement loop once it decides this is
 * the ordinary shape. */
static velo_ast_node_t *
parse_block_body(parser_t *p, velo_ast_node_t *n)
{
    p->block_depth++;
    while (!check(p, VELO_TOK_DEDENT) && !check(p, VELO_TOK_EOF)) {
        comment_attach_t c = take_comments(p, cur(p)->line);
        velo_ast_node_t *stmt = parse_stmt(p, &n->items);
        apply_comments(stmt, c);
        adopt(p, &n->items, stmt);
        if (p->failed) {
            p->block_depth--;
            velo_ast_free(n);
            return NULL;
        }
    }
    p->block_depth--;
    if (!expect(p, VELO_TOK_DEDENT, "a dedent ending the block")) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

/* block := (NEWLINE INDENT stmt+ DEDENT) | simple_stmt   -- the second form is
 * a one-line suite: `<header>: <simple stmt>` with the body on the header line.
 * Both produce a VELO_AST_BLOCK whose `items` hold the statement(s), so every
 * downstream consumer (typecheck, both backends, velofmt) is unaffected. */
static velo_ast_node_t *
parse_block_level(parser_t *p)
{
    const velo_token_t *t = cur(p);
    /* A one-line suite: a statement follows the colon on the SAME line (no
     * NEWLINE). The body is that single simple statement, wrapped in a block
     * identical to the indented form; parse_stmt consumes its own NEWLINE. */
    if (!check(p, VELO_TOK_NEWLINE)) {
        if (stmt_starts_block(p)) {
            return fail_at(p, VELO_ERROR_LANG_SYNTAX, cur(p)->line, cur(p)->col,
                           "a one-line suite body must be a simple statement, "
                           "not another block");
        }
        velo_ast_node_t *n = new_node(p, VELO_AST_BLOCK, t->line, t->col);
        if (n == NULL) {
            return NULL;
        }
        velo_ast_node_t *stmt = parse_stmt(p, &n->items);
        adopt(p, &n->items, stmt);
        if (p->failed) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    if (!expect(p, VELO_TOK_NEWLINE, "a newline before an indented block") ||
        !expect(p, VELO_TOK_INDENT, "an indented block")) {
        return NULL;
    }
    velo_ast_node_t *n = new_node(p, VELO_AST_BLOCK, t->line, t->col);
    if (n == NULL) {
        return NULL;
    }
    return parse_block_body(p, n);
}

/* One block level (counted). */
velo_ast_node_t *
parse_block(parser_t *p)
{
    if (!nest_enter(p)) {
        return NULL;
    }
    velo_ast_node_t *n = parse_block_level(p);
    nest_leave(p);
    return n;
}
