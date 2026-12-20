/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_stmt.c
 * @brief Statement checking.
 *
 * check_stmt, the defer exit-state checks and check_block with its
 * `@if`/`@for`/macro, invariant and parallel-for splices. Its siblings:
 * typecheck_stmt_assign.c (assignment targets), typecheck_stmt_pattern.c
 * (patterns and refinement guards), typecheck_stmt_loop.c (the `for`
 * statement and its loop-variable rule) and typecheck_stmt_flow.c (loop
 * stack, divergence, totality, the effect-free lint); the seam is
 * typecheck_stmt_internal.h. See typecheck.c's own top-of-file doc for the
 * two-pass checker this file is a satellite of.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/crossing.h" /* the E6 cells (the select CASE arm) */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_bulk_internal.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h"
#include "velo/lang/typecheck_stmt_internal.h"

/* Does pattern @p alt take every value of struct @p vdecl (an error variant,
 * a sum variant, or a struct): its struct pattern with only captures and `_`
 * fields (a literal field, `case Bad(0):`, tests the value, so the arm takes
 * only some instances)? A NULL @p vdecl is taken by nothing. */
bool
tc_pattern_takes_variant(tc_t *tc, const velo_ast_node_t *alt,
                         const velo_ast_node_t *vdecl)
{
    if (vdecl == NULL) {
        return false;
    }
    if (alt != NULL && alt->aux != VELO_AST_PAT_STRUCT) {
        /* `case Bad as b:` takes every instance of Bad: the variant test is
         * the whole test (a refinement type is not a struct and never
         * covers). */
        return tc_variant_as_decl(tc, alt) == vdecl;
    }
    if (alt == NULL || tc_pattern_struct_decl(tc, alt) != vdecl) {
        return false;
    }
    for (size_t fi = 0; fi < alt->items.count; fi++) {
        if (alt->items.items[fi]->aux != VELO_AST_PAT_CAPTURE &&
            alt->items.items[fi]->aux != VELO_AST_PAT_WILDCARD) {
            return false;
        }
    }
    return true;
}

/* Does struct pattern @p pt name an error variant of fallible @p subj? The
 * pattern resolves to its real struct decl first, compared by DECL IDENTITY
 * (struct_in_sum), not by its spelling: an alias-imported
 * variant spells neither the real name nor anything byte-equal to it, and two
 * modules can share a bare struct name. */
static bool
eu_pattern_names_variant(tc_t *tc, type_t subj, const velo_ast_node_t *pt)
{
    const velo_ast_node_t *pdecl = NULL;
    if (pt != NULL && pt->aux == VELO_AST_PAT_STRUCT) {
        pdecl = tc_pattern_struct_decl(tc, pt);
    } else if (pt != NULL) {
        pdecl = tc_variant_as_decl(tc, pt);
    }
    return pdecl != NULL && (subj.sdecl->kind == VELO_AST_SUM_DECL
                                 ? struct_in_sum(subj.sdecl, pdecl)
                                 : pdecl == subj.sdecl);
}

/* Is arm @p arm of a match over fallible @p subj an error arm: its pattern
 * names an error variant, or is an or of them only? */
static bool
eu_arm_is_error(tc_t *tc, type_t subj, const velo_ast_node_t *arm)
{
    const velo_ast_node_t *pt = arm != NULL ? arm->a : NULL;
    if (pt != NULL && pt->aux == VELO_AST_PAT_OR) {
        for (size_t k = 0; k < pt->items.count; k++) {
            if (!eu_pattern_names_variant(tc, subj, pt->items.items[k])) {
                return false;
            }
        }
        return pt->items.count > 0;
    }
    return eu_pattern_names_variant(tc, subj, pt);
}

/* tc_refuse_early_irrefutable_arm for MATCH @p node over @p subj, its error
 * arms marked when the subject is fallible (@p or_pass: the or-pattern pass,
 * after the arms are checked). True when it failed the check. */
static bool
refuse_early_irrefutable(tc_t *tc, const velo_ast_node_t *node, type_t subj,
                         bool subj_is_eu, bool or_pass)
{
    if (!subj_is_eu) {
        return tc_refuse_early_irrefutable_arm(tc, node, subj, NULL, or_pass);
    }
    bool *err = calloc(node->items.count, sizeof *err);
    if (err == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return true;
    }
    for (size_t i = 0; i < node->items.count; i++) {
        err[i] = eu_arm_is_error(tc, subj, node->items.items[i]);
    }
    bool failed = tc_refuse_early_irrefutable_arm(tc, node, subj, err, or_pass);
    free(err);
    return failed;
}

/* The first error variant of fallible @p subj (or variant of sum @p subj) with
 * no UNCONDITIONAL arm among the first @p upto arms of match @p node, or NULL
 * when every one has one.
 *
 * For a minted error SUM the variant is the IDENT errunion_sum_decl minted,
 * which carries the real struct decl (resolved_decl, stamped at the mint on
 * every check); a declared sum's variant carries it as named_decl (the sum
 * variant pass, every check). Coverage compares by DECL rather than by a
 * pattern's spelling, which an alias import would never match
 * (`case Alpha(msg):` where 'Alpha' is `from errs import EA as Alpha`). For the
 * single-error-struct case (no sum) the variant already IS the decl. */
static const velo_ast_node_t *
eu_uncovered_variant(tc_t *tc, type_t subj, const velo_ast_node_t *node,
                     size_t upto)
{
    bool sum = subj.sdecl->kind == VELO_AST_SUM_DECL;
    size_t nvar = sum ? subj.sdecl->items.count : 1;
    for (size_t vi = 0; vi < nvar && !tc->failed; vi++) {
        const velo_ast_node_t *v =
            sum ? subj.sdecl->items.items[vi] : subj.sdecl;
        const velo_ast_node_t *vdecl = !sum ? v
                                       : subj.sdecl->op == VELO_TOK_KW_ERROR
                                           ? v->resolved_decl
                                           : v->named_decl;
        /* Every variant is stamped on every check; a NULL here would read
         * as "not covered", silently. */
        assert(vdecl != NULL);
        bool covered = false;
        for (size_t ai = 0; ai < upto && !covered; ai++) {
            const velo_ast_node_t *ar = node->items.items[ai];
            const velo_ast_node_t *pt = ar->a;
            /* Only an UNGUARDED arm covers: a guard can fail at runtime, and
             * control would fall through to a capture arm typed at the OK
             * type — the exact hole the total-coverage rule exists to close.
             * A guarded error arm is fine as an EXTRA before the unguarded
             * one.
             *
             * A REFINEMENT PATTERN COUNTS AS GUARDED, and is asked of the
             * PATTERN rather than of `ar->b`: its predicate is spliced ONTO
             * that guard, so reading the guard would answer differently
             * before and after the splice — see pattern_has_refine. A
             * variant pattern (`case Bad as b:`) is no refinement:
             * tc_pattern_takes_variant counts it. */
            if (ar->b != NULL || pt == NULL ||
                (pattern_has_refine(pt) &&
                 tc_variant_as_decl(tc, pt) == NULL)) {
                continue;
            }
            /* An or of error variants covers each of its alternatives'. */
            bool alt_or = pt->aux == VELO_AST_PAT_OR;
            size_t nalt = alt_or ? pt->items.count : 1;
            for (size_t ki = 0; ki < nalt && !covered; ki++) {
                covered = tc_pattern_takes_variant(
                    tc, alt_or ? pt->items.items[ki] : pt, vdecl);
            }
        }
        if (!covered) {
            return v;
        }
    }
    return NULL;
}

/* Is @p v `<tmp>[k]`, a constant position of the temporary @p tmp? */
static bool
reads_position_of(const velo_ast_node_t *v, const velo_ast_node_t *tmp)
{
    return v != NULL && v->kind == VELO_AST_INDEX && v->a != NULL &&
           v->a->kind == VELO_AST_IDENT && v->b != NULL &&
           v->b->kind == VELO_AST_INT && v->a->text_len == tmp->text_len &&
           memcmp(v->a->text, tmp->text, tmp->text_len) == 0;
}

/* How many positions destructuring desugar @p blk (parser_stmt.c's
 * desugar_unpack: `{ <tmp> = rhs; t0 = <tmp>[0]; ... }`, a position read
 * ahead into a temporary `<v> = <tmp>[i]` after an element or field store,
 * a `_` target minted as its discard,
 * a nested target list a block of its own, an element store the checker
 * rewrote into `__setitem__(i, v)`) reads off its temporary @p let from the
 * front; *@p star when a starred target slices it. */
static size_t
unpack_positions(const velo_ast_node_t *blk, const velo_ast_node_t *let,
                 bool *star)
{
    size_t n = 0;
    *star = false;
    for (size_t i = 1; i < blk->items.count; i++) {
        const velo_ast_node_t *st = blk->items.items[i];
        const velo_ast_node_t *v =
            st->kind == VELO_AST_ASSIGN || st->kind == VELO_AST_LET ? st->b
            : st->kind == VELO_AST_EXPR_STMT && st->flag ? st->a /* `_ = v` */
            : st->kind == VELO_AST_BLOCK && st->items.count > 0 &&
                    st->items.items[0]->kind == VELO_AST_LET
                ? st->items.items[0]->b
            : st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
                    st->a->kind == VELO_AST_CALL && st->a->items.count > 0
                ? st->a->items.items[st->a->items.count - 1]
                : NULL;
        n += reads_position_of(v, let) ? 1 : 0;
        *star = *star || (v != NULL && v->kind == VELO_AST_SLICE &&
                          v->a != NULL && v->a->kind == VELO_AST_IDENT &&
                          v->a->text_len == let->text_len &&
                          memcmp(v->a->text, let->text, let->text_len) == 0);
    }
    return n;
}

/* The binding of a destructuring desugar's temporary (its first statement),
 * or NULL when @p blk is no such desugar. */
static const velo_ast_node_t *
unpack_temp_let(const velo_ast_node_t *blk)
{
    return blk->items.count >= 2 && block_is_unpack_desugar(blk)
               ? blk->items.items[0]
               : NULL;
}

/* A tuple LONGER than a destructuring's target list is refused here, as
 * Python refuses "too many values to unpack" (a short one already fails its
 * index); a List's length is a runtime fact (splice_unpack_surplus_check). */
static void
check_unpack_arity(tc_t *tc, const velo_ast_node_t *blk)
{
    const velo_ast_node_t *let = tc->failed ? NULL : unpack_temp_let(blk);
    if (let == NULL) {
        return;
    }
    bool star = false;
    size_t n = unpack_positions(blk, let, &star);
    sym_t *s = sym_find(tc, let->text, let->text_len);
    if (n == 0 || s == NULL || s->flow.ty.kind != TY_TUPLE ||
        s->flow.ty.nelems <= n) {
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, let,
            "cannot unpack %s into %zu targets (too many values)",
            tn(s->flow.ty), n);
}

/* Does a destructuring of a @p t read its positions through __getitem__
 * (a struct without one projects its fields, by their static count)? */
static bool
unpacks_through_getitem(type_t t)
{
    return t.kind == TY_STRUCT && t.sdecl != NULL &&
           method_lookup(t.sdecl, "__getitem__", 11) != NULL;
}

/* A destructuring's right side, checked right after its temporary's binding
 * and before any read of it. A Dict or Set is refused: CPython unpacks a
 * Dict's KEYS (`a, b = {"x": 1, "y": 2}` binds a = 'x', b = 'y') and a Set
 * in its hash order, where velo's positions would read d[0] and d[1]. A
 * struct is unpacked through its __getitem__ only when it has __len__ to
 * count against (splice_unpack_surplus_check); one WITHOUT __getitem__
 * projects its fields, so a field count other than the targets' is refused
 * here, before the positional reads are rewritten to field reads. */
static void
check_unpack_source(tc_t *tc, const velo_ast_node_t *blk)
{
    const velo_ast_node_t *let = tc->failed ? NULL : unpack_temp_let(blk);
    if (let == NULL) {
        return;
    }
    bool star = false;
    size_t n = unpack_positions(blk, let, &star);
    sym_t *s = sym_find(tc, let->text, let->text_len);
    if (s == NULL || (n == 0 && !star)) {
        return; /* a chain's temporary, `a = b = v`, is no destructuring */
    }
    type_t t = s->flow.ty;
    if (t.kind == TY_STRUCT && t.sdecl != NULL && !struct_is_extern(t.sdecl) &&
        !star && !unpacks_through_getitem(t) && t.sdecl->items.count != n) {
        /* CPython: "too many values to unpack (expected n)" / "not enough
         * values to unpack (expected n, got k)"; the field count is static. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, let,
                "cannot unpack %s into %zu targets (it has %zu fields)", tn(t),
                n, t.sdecl->items.count);
        return;
    }
    if (t.kind == TY_SERVED_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, let,
                "cannot unpack %s: it has no order to unpack; read the keys "
                "you need with d[k]",
                tn(t));
    } else if (t.kind == TY_DICT || t.kind == TY_SHARED_DICT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, let,
                "cannot unpack %s: name what to unpack, its .keys() or "
                ".items()",
                tn(t));
    } else if (t.kind == TY_SET || t.kind == TY_SHARED_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, let,
                "cannot unpack %s: a Set has no order to unpack; build a "
                "List in the order you need",
                tn(t));
    } else if (unpacks_through_getitem(t) &&
               method_lookup(t.sdecl, "__len__", 7) == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, let,
                "cannot unpack %s: a struct is unpacked through __len__ and "
                "__getitem__, and it has no __len__",
                tn(t));
    }
}

/* The count checks' message prefixes, CPython's: `a, b = [1, 2, 3]` raises
 * "ValueError: too many values to unpack (expected 2)", `a, b = [1]` "not
 * enough values to unpack (expected 2, got 1)" (the count got is left out). */
static const char k_unpack_surplus[] = "too many values to unpack (expected ";
static const char k_unpack_short[] = "not enough values to unpack (expected ";

/* Is @p n a surplus check splice_unpack_surplus_check made? By its shape:
 * the same tree is checked again (the VM oracle, then codegen). */
static bool
is_unpack_surplus_check(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_IF || n->b == NULL ||
        n->b->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *st = n->b->items.items[0];
    const velo_ast_node_t *call = st->kind == VELO_AST_EXPR_STMT ? st->a : NULL;
    const velo_ast_node_t *msg =
        call != NULL && call->kind == VELO_AST_CALL && call->items.count == 1
            ? call->items.items[0]
            : NULL;
    size_t k = sizeof k_unpack_surplus - 1;
    return msg != NULL && msg->kind == VELO_AST_STRING &&
           msg->text_len > k + 1 &&
           memcmp(msg->text + 1, k_unpack_surplus, k) == 0;
}

/* Is @p n the binding of a struct's count, `<tmp>n = len(<tmp>)` (the name
 * the temporary's plus `n`: the parser's temporaries end in a digit)? */
static bool
is_unpack_count_temp(const velo_ast_node_t *n, const velo_ast_node_t *let)
{
    return n != NULL && n->kind == VELO_AST_LET &&
           n->text_len == let->text_len + 1 &&
           memcmp(n->text, let->text, let->text_len) == 0 &&
           n->text[let->text_len] == 'n';
}

/* `if <count> <op> n: fault("<prefix>n)")`; owns @p count. NULL on OOM. */
static velo_ast_node_t *
unpack_count_check(tc_t *tc, const velo_ast_node_t *at, velo_ast_node_t *count,
                   velo_token_kind_t op, const char *prefix, size_t n)
{
    char msg[64];
    int mlen = snprintf(msg, sizeof msg, "%s%zu)", prefix, n);
    velo_ast_node_t *cond =
        derive_bin(at, op, count, derive_int(tc, at, (long long)n));
    velo_ast_node_t *call = derive_builtin_call(
        at, "fault", 5, derive_string(tc, at, msg, (size_t)mlen));
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
    if (!derive_stmt(body, derive_expr_stmt(at, call))) {
        velo_ast_free(body);
        velo_ast_free(cond);
        return NULL;
    }
    return derive_if(at, cond, body, NULL, false);
}

/* Splice @p nodes (@p k <= 3 of them, each owned; a NULL is OOM) into
 * @p blk at position 1, in order. false on OOM (failed; the ones not yet
 * appended are freed). */
static bool
splice_after_temp(tc_t *tc, velo_ast_node_t *blk, velo_ast_node_t **nodes,
                  size_t k)
{
    size_t i = 0;
    for (; i < k; i++) {
        if (nodes[i] == NULL || !ast_items_append(&blk->items, nodes[i])) {
            break;
        }
    }
    if (i < k) {
        for (size_t j = i; j < k; j++) {
            velo_ast_free(nodes[j]);
        }
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, blk, "out of memory");
        return false;
    }
    /* Appended, then rotated to position 1 (the void casts as in
     * splice_invariant_check's memmove). */
    assert(k <= 3);
    size_t count = blk->items.count;
    velo_ast_node_t *tail[3];
    memcpy((void *)tail, (const void *)&blk->items.items[count - k],
           k * sizeof(velo_ast_node_t *));
    memmove((void *)&blk->items.items[1 + k],
            (const void *)&blk->items.items[1],
            (count - k - 1) * sizeof(velo_ast_node_t *));
    memcpy((void *)&blk->items.items[1], (const void *)tail,
           k * sizeof(velo_ast_node_t *));
    return true;
}

/* A destructuring of a List, range, bytes, str (by byte), Array or Tensor (its
 * first axis) with no starred target (a star takes the surplus) faults when it
 * is longer than its targets, as Python's does: `if len(<tmp>) > n:
 * fault("too many values to unpack (expected n)")`, spliced right after the
 * temporary's binding (just checked, so its type is known), before any read of
 * it, stamped from the statement (a
 * short List faults its index). A struct read through __getitem__
 * (check_unpack_source: it has __len__) is counted once, `<tmp>n = len(<tmp>)`,
 * and checked both ways, since its __getitem__ need not fault on a position
 * past its end. A tuple's surplus is check_unpack_arity's compile error. Not
 * under `quiet` (the provisional pass never mutates). false on OOM (failed). */
static bool
splice_unpack_surplus_check(tc_t *tc, velo_ast_node_t *blk)
{
    const velo_ast_node_t *let = unpack_temp_let(blk);
    if (tc->failed || tc->quiet || let == NULL ||
        is_unpack_surplus_check(blk->items.items[1]) ||
        is_unpack_count_temp(blk->items.items[1], let)) {
        return true;
    }
    sym_t *s = sym_find(tc, let->text, let->text_len);
    bool star = false;
    size_t n = unpack_positions(blk, let, &star);
    if (s == NULL || star || n == 0) {
        return true;
    }
    if (s->flow.ty.kind == TY_LIST || s->flow.ty.kind == TY_RANGE ||
        s->flow.ty.kind == TY_BYTES || s->flow.ty.kind == TY_STRING ||
        s->flow.ty.kind == TY_ARRAY) {
        velo_ast_node_t *chk = unpack_count_check(
            tc, blk,
            derive_builtin_call(blk, "len", 3,
                                derive_ident(blk, let->text, let->text_len)),
            VELO_TOK_GT, k_unpack_surplus, n);
        return splice_after_temp(tc, blk, &chk, 1);
    }
    if (!unpacks_through_getitem(s->flow.ty)) {
        return true;
    }
    char nm[64];
    if (let->text_len + 2 > sizeof nm) {
        return true; /* not a parser temporary */
    }
    memcpy(nm, let->text, let->text_len);
    nm[let->text_len] = 'n';
    const char *cnt = velo_ast_own_text((velo_ast_node_t *)tc->program, nm,
                                        let->text_len + 1);
    uint32_t clen = let->text_len + 1;
    velo_ast_node_t *bind = cnt != NULL ? derive_node(VELO_AST_LET, blk) : NULL;
    velo_ast_node_t *len = derive_builtin_call(
        blk, "len", 3, derive_ident(blk, let->text, let->text_len));
    if (bind == NULL || len == NULL) {
        velo_ast_free(bind);
        velo_ast_free(len);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, blk, "out of memory");
        return false;
    }
    bind->text = cnt;
    bind->text_len = clen;
    bind->b = len;
    velo_ast_node_t *nodes[3] = {
        bind,
        unpack_count_check(tc, blk, derive_ident(blk, cnt, clen), VELO_TOK_GT,
                           k_unpack_surplus, n),
        unpack_count_check(tc, blk, derive_ident(blk, cnt, clen), VELO_TOK_LT,
                           k_unpack_short, n),
    };
    return splice_after_temp(tc, blk, nodes, 3);
}

/* True when @p n is the bare name `_`, the discard. */
static bool
is_discard_name(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text_len == 1 &&
           n->text[0] == '_';
}

/* `_ = e`: `_` is the discard, not a name. The parser mints
 * the discard already; an ASSIGN to `_` reaching here (a chain, a minted
 * node) is rewritten by the same rule (velo_ast_assign_to_discard), so both
 * backends lower it as the bare statement they already handle and the
 * silent-drop rule (check_stmt's EXPR_STMT arm) lets it through. A LET or an
 * augmented assignment to `_` is an error: neither has a value to keep. True
 * when the statement was a discard (rewritten or reported). */
static bool
rewrite_discard_assign(tc_t *tc, velo_ast_node_t *node)
{
    if (node->kind == VELO_AST_LET) {
        if (node->text_len != 1 || node->text[0] != '_') {
            return false;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'_' is the discard and binds nothing, so it takes no "
                "annotation and no 'mut'; write `_ = <expr>`");
        return true;
    }
    if (!is_discard_name(node->a)) {
        return false;
    }
    if (node->op != VELO_TOK_ASSIGN) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'_' is the discard and holds no value, so an augmented "
                "assignment to it has nothing to update");
        return true;
    }
    if (tc->quiet) {
        /* The provisional pass must not mutate the tree. */
        (void)check_expr(tc, node->b);
        return true;
    }
    (void)velo_ast_assign_to_discard(node);
    return true;
}

/* A statement `<x>.cancel()` whose x is an open Domain's `as` name: the
 * Domain's cancel. With no open Domain of that name it is a method call
 * (on the local or module x; an unbound x is "unbound name"), except that
 * inside a Domain block an unbound x is refused as an unknown domain. A
 * local x bound inside that Domain's block (`for x in`, `x = ...`) is the
 * newer name, so its own `cancel()` runs; one bound
 * before the block opened is refused rather than guessed. Only the
 * innermost Domain may be cancelled. In the recording pass
 * the statement becomes VELO_AST_CANCEL, text = x, which both backends
 * lower. True when the statement was this form (handled, failed or
 * rewritten). */
static bool
domain_cancel_stmt(tc_t *tc, const velo_ast_node_t *node)
{
    velo_ast_node_t *call = node->a;
    if (call == NULL || call->kind != VELO_AST_CALL || call->items.count != 0 ||
        call->a == NULL || call->a->kind != VELO_AST_ATTR ||
        call->a->text_len != 6 || memcmp(call->a->text, "cancel", 6) != 0 ||
        call->a->a == NULL || call->a->a->kind != VELO_AST_IDENT) {
        return false;
    }
    const velo_ast_node_t *x = call->a->a;
    const sym_t *s = sym_find(tc, x->text, x->text_len);
    const bool local = s != NULL;
    int dom = -1;
    for (int k = tc->n_domains - 1; k >= 0 && dom < 0; k--) {
        if (tc->domains[k].len == x->text_len &&
            memcmp(tc->domains[k].name, x->text, x->text_len) == 0) {
            dom = k;
        }
    }
    if (dom < 0) {
        if (tc->n_domains == 0 || tc_module_base(tc, x) >= 0 ||
            tc_name_user_bound(tc, x->text, x->text_len)) {
            return false; /* a method call: a value's own `cancel()` */
        }
        tc_fail(tc, VELO_ERROR_LANG_NAME, x,
                "cancel refers to an unknown domain '%.*s'", (int)x->text_len,
                x->text);
        return true;
    }
    if (local && (int)(s - tc->syms) >= tc->domains[dom].nsyms) {
        return false; /* bound in the block: the newer name */
    }
    if (local) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                "'%.*s' names both an open Domain and a local here, so "
                "`%.*s.cancel()` is ambiguous; rename one",
                (int)x->text_len, x->text, (int)x->text_len, x->text);
        return true;
    }
    if (dom != tc->n_domains - 1) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                "cancel refers to an unknown domain '%.*s'", (int)x->text_len,
                x->text);
        return true;
    }
    if (!tc->quiet) {
        velo_ast_node_t *n = (velo_ast_node_t *)node;
        n->kind = VELO_AST_CANCEL;
        n->text = x->text;
        n->text_len = x->text_len;
        n->line = x->line;
        n->col = x->col;
        n->a = NULL;
        velo_ast_free(call);
    }
    return true;
}

static void
check_stmt(tc_t *tc, const velo_ast_node_t *node)
{
    /* `xs[f()] = g()` runs g() first: the statement becomes a block that
     * holds the value in a temporary, and is checked as that block. */
    (void)tc_order_value_first(tc, (velo_ast_node_t *)node);
    /* `assert a == b` reports both values: it may become such a block. */
    tc_assert_render(tc, (velo_ast_node_t *)node);
    /* A statement may fault, and a fault runs the armed defers (§10 of
     * docs/defer-on-cancel-design.md); arming one is not a position. The
     * record is resolved against the may-fault rule (fault_check_decl). */
    if (node->kind != VELO_AST_DEFER) {
        flow_fault_at(tc, node);
    }
    switch (node->kind) {
    case VELO_AST_BLOCK:
        /* A nested statement block (the `with … as f:` desugar). */
        check_block(tc, node);
        check_unpack_arity(tc, node);
        tc->order_let = NULL; /* a value-first block's store is checked */
        return;
    case VELO_AST_LET:
    case VELO_AST_ASSIGN:
        if (rewrite_discard_assign(tc, (velo_ast_node_t *)node)) {
            if (node->kind == VELO_AST_EXPR_STMT) {
                check_stmt(tc, node); /* the rewritten discard `e` */
            }
            return;
        }
        if (node->a != NULL && node->a->kind == VELO_AST_SLICE &&
            velo_token_is_augassign(node->op)) {
            /* the augmented forms below would mutate the slice's COPY */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a slice takes only plain `=`: `xs[a:b] = ys` (an "
                    "augmented assignment to a slice is not supported)");
            return;
        }
        if (node->kind == VELO_AST_ASSIGN &&
            tc_set_bulk_aug(tc, (velo_ast_node_t *)node)) {
            if (node->kind == VELO_AST_EXPR_STMT) {
                check_stmt(tc, node); /* the rewritten `update(t, e)` */
            }
            return;
        }
        if (node->kind == VELO_AST_ASSIGN &&
            tc_list_aug(tc, (velo_ast_node_t *)node)) {
            if (node->kind == VELO_AST_EXPR_STMT) {
                check_stmt(tc, node); /* the rewritten `extend(xs, ys)` */
            }
            return;
        }
        check_assign_target(tc, node);
        check_spawn_handle_read(tc, node);
        return;
    case VELO_AST_FAIL: {
        /* `fail e` — return the error value from a fallible task: the
         * enclosing return must be an error union and e must fit its ERROR
         * half (the ok half never admits an error implicitly; see
         * assignable). */
        if (tc->in_defer) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'fail' inside a defer body: a defer runs AT an exit, "
                    "so it cannot introduce one");
            return;
        }
        if (tc_in_parallel_body(tc)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'fail' cannot leave a parallel for: the iterations run "
                    "concurrently; record the failure in the slot (e.g. a "
                    "sentinel value) and fail after the loop");
            return;
        }
        if (tc->cur_ret.kind != TY_ERRUNION) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'fail' requires the enclosing task to be declared "
                    "fallible ('-> T ! E'); it returns %s",
                    tn(tc->cur_ret));
            return;
        }
        type_t e = check_expr(tc, node->a);
        if (tc->failed) {
            return;
        }
        tc_note_return(tc, node->a, 0); /* the caller's match binds it */
        flow_exit(tc, TC_EXIT_ERROR, -1, node); /* defers and errdefers */
        const velo_ast_node_t *err = tc->cur_ret.sdecl;
        bool ok_err =
            e.kind == TY_STRUCT && e.sdecl != NULL &&
            (err->kind == VELO_AST_SUM_DECL ? struct_in_sum(err, e.sdecl)
                                            : err == e.sdecl);
        if (!ok_err) {
            char have[96];
            errset_name(err, have, sizeof have);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "failing with %s, which is not in this task's error set "
                    "(%s)",
                    tn(e), have);
        }
        return;
    }
    case VELO_AST_DEFER: {
        if (node->flag && tc->in_defer) {
            /* An errdefer runs only on an error-propagation exit of its
             * block; fail / `!` / return are banned in a defer body, so no
             * such exit exists there and it could never fire. */
            tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED, node,
                    "'errdefer' inside a defer body can never run (a defer "
                    "body has no error exit)");
            return;
        }
        /* The body checks in the current scope. A defer at this body's own
         * top level (written or macro-spliced) is refused below. */
        bool saved = tc->in_defer;
        int saved_depth = tc->defer_loop_depth;
        tc->in_defer = true;
        tc->defer_loop_depth = tc->n_loops;
        int nsyms_before = tc->nsyms;
        int saved_dn = tc->defer_nsyms;
        uint32_t saved_dl = tc->defer_decl_line;
        tc->defer_nsyms = nsyms_before;
        tc->defer_decl_line = node->line;
        sym_snap_t entry_snap;
        sym_snap(tc, &entry_snap);
        /* The body runs at scope exit, not here: a proof of presence made
         * at this site says nothing then, so it proves only what it tests
         * itself (tc_unprove_optionals). */
        tc_unprove_save_t unproved;
        tc_unprove_optionals(tc, &unproved);
        check_block(tc, node->b);
        tc_reprove_optionals(tc, &unproved, node->b);
        /* Defer-in-defer at the body's own top level: the parser does not
         * ban it (written source and a macro's `@quote`, parsed outside any
         * defer and spliced in afterwards, then follow ONE rule): refuse it
         * over the expanded body (the scan runs AFTER check_block, which
         * expands the splices). Only a defer armed at the
         * body's OWN top level diverges (a nested BLOCK arms and runs at that
         * block's exit, which both backends agree on), so a `with`'s
         * synthesized close-defer (it lives in its own block) stays legal. */
        for (size_t di = 0; node->b != NULL && di < node->b->items.count;
             di++) {
            if (node->b->items.items[di]->kind == VELO_AST_DEFER) {
                tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED,
                        node->b->items.items[di],
                        "'defer' inside a defer body is not supported");
                break;
            }
        }
        /* the body runs at scope exit, after the code that
         * follows, so an assignment inside it must not make a declared-but-
         * unassigned OUTER local definitely assigned for that code (the VM
         * prints the zero, native declines), and a rebinding of a moved
         * handle inside it must not revive the name there. Each
         * OUTER symbol takes the `defer_exit` rules of TC_FLOW_FACTS against
         * its entry state. */
        for (int i = 0; i < nsyms_before && i < entry_snap.nsyms &&
                        i < tc->nsyms && !tc->failed;
             i++) {
            flow_defer_exit(&tc->syms[i].flow, &entry_snap.syms[i].flow);
        }
        sym_snap_free(&entry_snap);
        tc->defer_nsyms = saved_dn;
        tc->defer_decl_line = saved_dl;
        tc->in_defer = saved;
        tc->defer_loop_depth = saved_depth;
        /* every outer local the body names is now pinned to its
         * type until the enclosing block ends (check_block clears it). Names
         * first bound INSIDE the body are the body's own. */
        for (int i = 0; i < nsyms_before && i < tc->nsyms && !tc->failed; i++) {
            sym_t *s = &tc->syms[i];
            if (s->flow.defer_line == 0 &&
                subtree_names_ident(node->b, s->name, s->len)) {
                s->flow.defer_line = node->line;
                s->flow.defer_depth = tc->block_depth;
            }
        }
        /* a local first bound INSIDE the body is the body's own
         * and runs at scope exit, after the code that follows — so it must
         * not be readable there (the VM faults "unbound name", native read
         * the C variable). Popped rather than marked: nothing reads a
         * body-local entry after the body, and a later normal binding of
         * the same name then starts fresh. */
        if (!tc->failed && tc->nsyms > nsyms_before) {
            tc->nsyms = nsyms_before;
        }
        /* armed from here; every exit that leaves the
         * block from now on folds its state into this defer's accumulator,
         * which the end-of-block re-check reads (check_block_stmts). */
        flow_defer_arm(tc, node);
        return;
    }
    case VELO_AST_YIELD: {
        /* `yield e` in a generator body: e checks against the declared
         * element type (the `-> yields T`), widening as a return would. The
         * parser rejects a yield outside a generator and inside a defer body
         * in written source, but a YIELD reaches here from a macro too: an
         * item macro that reuses a reflected generator body (its yields are
         * `Opaque`) in a sibling it builds without `is_generator`, or inside
         * a `Defer`, never went through the parser's context flags. Refuse
         * both here with the parser's wording. */
        if (!tc->in_generator) {
            tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED, node,
                    "'yield' is only valid inside a generator task "
                    "(`-> yields T`)");
            return;
        }
        if (tc->in_defer) {
            tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED, node,
                    "'yield' inside a defer body is not supported (a "
                    "defer runs at an exit edge, after the generator's "
                    "body has ended)");
            return;
        }
        type_t y = check_expr_expected(tc, node->a, tc->gen_elem);
        /* No flow_exit: an instance abandoned at this yield runs
         * the defers armed here, but a generator body cannot suspend, so no
         * `spawn` in it moves a handle and the edge carries no state the
         * defer re-check reads. */
        if (!tc->failed && !assignable(y, tc->gen_elem)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "yielding %s from a generator declared `-> yields %s`",
                    tn(y), tn(tc->gen_elem));
        } else {
            mark_widen(node->a, y, tc->gen_elem);
        }
        tc_note_return(tc, node->a, 1); /* an element of the result */
        tc_unprove_fields(tc);
        return;
    }
    case VELO_AST_RETURN: {
        if (tc->in_defer) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'return' inside a defer body: a defer runs AT an exit, "
                    "so it cannot introduce one");
            return;
        }
        /* A parallel for body runs apart from the enclosing task, so a
         * `return` there could leave neither it nor the loop: refused, like
         * break/continue. */
        if (tc_in_parallel_body(tc)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'return' cannot leave a parallel for: the iterations "
                    "run concurrently; end the body in each slot's value "
                    "(compute it with an if/else on a local)");
            return;
        }
        if (tc->in_generator) {
            /* A generator's bare return is EXHAUSTION — no value to check
             * against the rewritten List[T]. A valued return is a parse
             * error in a hand-written body, but a macro's `@quote` is parsed
             * in the (non-generator) macro task and only spliced here, so the
             * parser never saw it: refuse it at the splice. */
            if (node->a != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "a generator returns its yields; use a bare "
                        "`return`");
            }
            /* Exhaustion runs the defers. Kept for completeness: a generator
             * body cannot spawn, so no test can reach a move here. */
            flow_exit(tc, TC_EXIT_RETURN, -1, node);
            return;
        }
        /* The declared return type flows into a `return lambda …` so its params
         * infer (`task make() -> (int) -> int: return lambda x: x + 1`). */
        /* A fallible task's value is expected at its ok half. */
        type_t want =
            tc->cur_ret.kind == TY_ERRUNION && tc->cur_ret.elem != NULL
                ? *tc->cur_ret.elem
                : tc->cur_ret;
        type_t v = node->a != NULL ? check_expr_expected(tc, node->a, want)
                                   : scalar(TY_NONE);
        if (!tc->failed && errunion_holds_error(v, tc->cur_ret) &&
            !assignable(v, want)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "returning the error %s from a task or method declared "
                    "to return %s: it fails with `fail`, not `return`",
                    tn(v), tn(tc->cur_ret));
        } else if (!tc->failed && !assignable(v, tc->cur_ret)) {
            char hint[256];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "returning %s from a task declared to return %s%s", tn(v),
                    tn(tc->cur_ret),
                    protocol_receiver_hint(v, tc->cur_ret, hint, sizeof hint));
        } else {
            /* An annotated float return widens an int result (cur_ret is ANY
             * for an unannotated task, so this no-ops there). */
            mark_widen(node->a, v, tc->cur_ret);
        }
        tc_note_return(tc, node->a, 0); /* DEC-802-4 (b) */
        /* the ok exit runs every armed `defer` (an `errdefer`
         * only when the value was a propagating `!`, folded there). */
        flow_exit(tc, TC_EXIT_RETURN, -1, node);
        /* Fold into the inferred return type (used only when unannotated).
         * During the quiet inference pre-pass an unresolved return (a
         * forward-reference call whose callee's return isn't inferred yet)
         * types to TY_ANY; treat it as the identity — skip it, so it does not
         * poison the join — and note it so a body whose every return was
         * unresolved stays TY_ANY rather than inferring void (see check_task).
         * Once the accumulator is TY_ANY from a real concrete-vs-concrete
         * disagreement it stays that way: type_join treats TY_ANY as the
         * identity, so without the sticky guard an `int, str, int` fold would
         * collapse back to int and hide the ambiguity (unconditional — the
         * erasure would apply in Pass 2 too). */
        if (tc->quiet && v.kind == TY_ANY) {
            tc->ret_unresolved = true;
        } else if (!tc->ret_seen) {
            tc->ret_acc = v;
            tc->ret_seen = true;
        } else if (tc->ret_acc.kind == TY_ANY) {
            /* a real ambiguity is sticky; a later concrete return must not
             * erase it */
        } else {
            tc->ret_acc = type_join(tc, tc->ret_acc, v);
        }
        return;
    }
    case VELO_AST_IF: {
        /* The condition is a BOOL (require_bool_cond — truthiness is
         * gone). The arms are mutually exclusive:
         * snapshot around them and MERGE their exit states (see sym_merge) so
         * a name they leave at different types is poisoned, not silently
         * last-arm-typed. An elif chain composes: the nested IF snapshots its
         * own entry (this if's restored else-path state).
         *
         * sym_merge's `maybe_unassigned` fold assumes BOTH sides
         * it is given are LIVE, reachable exits — so an arm that DIVERTS
         * (stmt_diverts: return/fail/break/continue, or a nested construct
         * that itself always does) never reaches the join and must not be
         * merged in at all; the OTHER, surviving arm's state (already
         * current, or restored from its snapshot) is simply the answer. (A
         * break/continue arm's state is not lost: the jump itself folded it
         * into its target loop's merge — tc_loop_edges_t.) Only
         * when BOTH arms diverge does the fallback below still call
         * sym_merge unconditionally — the code after the `if` is unreachable
         * either way, so which state it ends up with cannot matter. */
        require_bool_cond(tc, check_expr(tc, node->a), node->a,
                          "an 'if' condition");
        /* Each arm runs on its edge of the condition: a None test there
         * proves an optional present (tc_narrow_cond). */
        sym_snap_t entry;
        sym_snap(tc, &entry);
        tc_narrow_cond(tc, node->a, true);
        check_block(tc, node->b);
        bool then_dead = block_diverts(tc, node->b);
        if (node->c != NULL) {
            sym_snap_t post_then;
            sym_snap(tc, &post_then);
            sym_restore(tc, &entry);
            tc_narrow_cond(tc, node->a, false);
            if (node->c->kind == VELO_AST_IF) {
                check_stmt(tc, node->c); /* elif */
            } else {
                check_block(tc, node->c); /* else */
            }
            bool else_dead = stmt_diverts(tc, node->c);
            if (then_dead && !else_dead) {
                /* the 'then' arm never reaches the join; tc->syms (the
                 * else/elif arm's exit, already current) is the answer. */
            } else if (else_dead && !then_dead) {
                sym_restore(tc, &post_then);
            } else {
                sym_merge(tc, &post_then, entry.nsyms);
            }
            sym_snap_free(&post_then);
        } else if (then_dead) {
            /* No else, and the 'then' arm diverges: the only live path is
             * the implicit fall-through, the entry on the false edge. */
            sym_restore(tc, &entry);
            tc_narrow_cond(tc, node->a, false);
        } else if (!tc_cond_tests_none(node->a)) {
            /* No else: the fall-through path is the entry state. */
            sym_merge(tc, &entry, entry.nsyms);
        } else {
            /* ... on the condition's false edge, which may prove a name. */
            sym_snap_t post_then;
            sym_snap(tc, &post_then);
            sym_restore(tc, &entry);
            if (tc_narrow_cond(tc, node->a, false)) {
                sym_snap_t fall;
                sym_snap(tc, &fall);
                sym_restore(tc, &post_then);
                sym_merge(tc, &fall, entry.nsyms);
                sym_snap_free(&fall);
            } else {
                sym_restore(tc, &post_then);
                sym_merge(tc, &entry, entry.nsyms);
            }
            sym_snap_free(&post_then);
        }
        sym_snap_free(&entry);
        return;
    }
    case VELO_AST_WHILE: {
        /* The condition is a BOOL (require_bool_cond). The body may run
         * zero times, so its exit state merges against the entry state — and
         * iteration N+1's body ENTRY is iteration N's EXIT (the back-edge):
         * merge the exit into the entry, and while that weakens anything,
         * re-check the body under the merged state (flow_loop_fixpoint)
         * so a top-of-body use of a name whose type diverges
         * across the back-edge errors. Without the re-check the use is typed
         * from the pre-loop state while the runtime value carries the
         * mid-body rebind's type — the VM mangles exactly that shape.
         * Ordinary loops (nothing diverges) check once. */
        /* a `parallel while` body must be synchronous.
         */
        if (node->is_parallel && !check_parallel_body_sync(tc, node, node->b)) {
            return;
        }
        /* (L-DEC-2/3): EVERY `parallel while` is rejected —
         * a result binding needs a SIZED iterable to pre-allocate from (§10.1),
         * and a `while` has no iterable at all (nor a per-iteration index to
         * store a slot at), so it can never satisfy that. This holds for BOTH
         * the bound and the bare form, so the ONE message points straight at
         * the construct that works rather than suggesting a bound `parallel
         * while` that would itself be rejected (review Should-fix). The parser
         * still accepts the shape (see parse_stmt), so this is a friendly
         * diagnostic rather than a parse error. */
        if (node->is_parallel) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a parallel while has no sized iterable to pre-allocate "
                    "a result from; use 'parallel for' over a range or a "
                    "sized collection instead");
            return;
        }
        /* The entry is snapshotted BEFORE the condition: the condition is
         * the loop head, so it is part of every pass. */
        sym_snap_t entry;
        sym_snap(tc, &entry);
        /* the body's break/continue edges (see tc_loop_edges_t) */
        tc_loop_edges_t edges = {.entry_nsyms = entry.nsyms,
                                 .outer_depth = tc->block_depth};
        int pf_boundary = -1; /* pass-1's parallel boundary */
        tc_loop_repass_t rp = {.node = node, .body = node->b, .edges = &edges};
        while_check_head(tc, &rp);
        if (!tc->failed && tc_loop_push(tc, node, &edges)) {
            pf_boundary = tc->loops[tc->n_loops - 1].boundary;
            check_block(tc, node->b);
            tc_loop_pop(tc);
        }
        if (!tc->failed) {
            /* The back edge is the fall-through end JOINED WITH every
             * `continue`, so a fact a continue path weakens drives
             * a re-check exactly like one the fall-through weakens; the
             * body is re-checked until the head stops weakening (a refinement
             * lost two hops round the back edge reaches the head only on the
             * second trip). */
            rp.pf_boundary = pf_boundary;
            tc_loop_fix_t fx = {.loop = node,
                                .edges = &edges,
                                .entry = &entry,
                                .body_falls_through =
                                    !block_diverts(tc, node->b),
                                .recheck = while_recheck,
                                .ctx = &rp};
            flow_loop_fixpoint(tc, &fx);
        }
        sym_merge(tc, &entry, entry.nsyms);
        if (rp.post_cond.syms != NULL && !tc->failed) {
            /* The post-loop rule (design 2.4): the loop leaves through a
             * false condition, so the state after the condition on the
             * final head is joined in -- not only the entry, which lacks the
             * condition's effects (pin w2). */
            sym_merge(tc, &rp.post_cond, rp.post_cond.nsyms);
        }
        /* `while True:` leaves ONLY through a `break`, never
         * through a false condition or a zero-trip entry, so a name every
         * break edge has definitely assigned is definitely assigned past the
         * loop although the entry and fall-through joins say otherwise. The
         * ordinary join stays (the break edges are recorded mostly on pass 1
         * and miss facts only a later pass or a `weakens=no` column carries);
         * only `maybe_unassigned` is relaxed, and not for a name declared
         * without a value (a valueless re-declaration un-assigns it). */
        sym_snap_t brk_only = {0};
        bool brk_only_have = false;
        if (!tc->failed && node->a->kind == VELO_AST_BOOL && node->a->flag &&
            edges.have_brk) {
            brk_only = edges.brk;
            brk_only.syms = NULL;
            brk_only.nsyms = 0;
            sym_snap_t *src = &edges.brk;
            if (src->nsyms > 0 && src->syms != NULL) {
                brk_only.syms = malloc((size_t)src->nsyms * sizeof(sym_t));
                if (brk_only.syms == NULL) {
                    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node,
                            "out of memory");
                } else {
                    memcpy(brk_only.syms, src->syms,
                           (size_t)src->nsyms * sizeof(sym_t));
                    brk_only.nsyms = src->nsyms;
                    brk_only_have = true;
                }
            }
        }
        flow_loop_edges_finish(tc, &edges); /* + every `break` edge */
        if (brk_only_have && !tc->failed) {
            for (int i = 0; i < tc->nsyms; i++) {
                sym_t *cs = &tc->syms[i];
                if (!cs->flow.maybe_unassigned || cs->flow.declared_unset) {
                    continue;
                }
                for (int k = brk_only.nsyms - 1; k >= 0; k--) {
                    const sym_t *bs = &brk_only.syms[k];
                    if (bs->len == cs->len &&
                        memcmp(bs->name, cs->name, cs->len) == 0) {
                        if (!bs->flow.maybe_unassigned &&
                            !bs->flow.declared_unset) {
                            cs->flow.maybe_unassigned = false;
                        }
                        break;
                    }
                }
            }
        }
        sym_snap_free(&brk_only);
        sym_snap_free(&rp.post_cond);
        sym_snap_free(&entry);
        return;
    }
    case VELO_AST_MATCH: {
        /* Match the subject against each arm's pattern (which binds captures),
         * then check the optional guard (a BOOL, require_bool_cond) and
         * body. No
         * exhaustiveness requirement — an unmatched subject falls through. */
        if (node->items.count == 0) {
            /* The parser's rule for written source; a procedural macro's
             * `Match(subject, [])` never went through it. */
            tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED, node,
                    "a match needs at least one case");
            return;
        }
        type_t subj = check_expr(tc, node->a);
        /* A `T | None` subject (DEC-OPT-9): `case None:` takes the absent
         * value, every other arm but `_` and a capture of the whole optional
         * matches a present one's payload (check_optional_arm_pattern). */
        bool subj_opt = subj.kind == TY_OPTIONAL && subj.elem != NULL;
        type_t payload = subj_opt ? *subj.elem : subj;
        bool takes_none = false;
        for (size_t ai = 0; ai < node->items.count; ai++) {
            takes_none =
                takes_none || tc_match_arm_takes_none(node->items.items[ai]);
        }
        /* The subject local itself is proved present in every arm that
         * matches only a present value (an arm's guard runs after its
         * pattern and cannot rebind: a walrus is hoisted before the
         * statement). */
        const velo_ast_node_t *subj_id =
            subj_opt && node->a->kind == VELO_AST_IDENT ? node->a : NULL;
        /* ENUM-MATCH TOTALITY (L4, see enum_match_is_total's doc), computed
         * HERE — in the exact scope `subj` was just resolved in, before any
         * arm's capture can perturb it (a capture persists into the outer
         * scope past the match, so waiting until after the arm loop below
         * would let an oddly-named binding shadow an enum/module name the
         * resolver reads). Recorded on the node itself rather than derived
         * later from node->a->rtype, which only velo_lang_typecheck_types
         * populates — see resolve_attr_enum_decl's doc for why that would
         * make the two checker entry points disagree. */
        /* Over a `T | None` subject the payload's rule decides, and only
         * beside an unguarded `case None:`. A sum takes None itself
         * (assignable admits it), so an unconditional arm per variant is
         * total only beside that arm over a bare sum subject too. */
        ((velo_ast_node_t *)node)->flag =
            ((!subj_opt || takes_none) &&
             ((payload.kind == TY_ENUM && payload.sdecl != NULL &&
               !enum_is_flags(payload.sdecl) &&
               enum_match_is_total(tc, payload.sdecl, node)) ||
              match_has_irrefutable_tuple_arm(payload, node) ||
              tc_tuple_match_is_total(tc, payload, node))) ||
            (takes_none && payload.kind == TY_SUM && payload.sdecl != NULL &&
             payload.sdecl->kind == VELO_AST_SUM_DECL &&
             eu_uncovered_variant(tc, payload, node, node->items.count) ==
                 NULL);
        /* A FALLIBLE subject (`T ! E`, docs/lang/error-model.md): each
         * struct-pattern arm naming an error variant matches against the
         * ERROR half (the single error struct, or the synthesized sum —
         * existing sum dispatch); every other arm (a capture, a wildcard, a
         * literal, an ok-struct pattern) matches against the OK type. The
         * match must handle EVERY error variant — a fallible result cannot
         * be partially matched, or a capture arm would silently bind an
         * error at the ok type. */
        type_t ok_subj = subj;
        type_t err_subj = subj;
        bool subj_is_eu = subj.kind == TY_ERRUNION && subj.sdecl != NULL;
        if (!tc->failed &&
            refuse_early_irrefutable(tc, node, subj, subj_is_eu, false)) {
            return;
        }
        if (subj_is_eu) {
            ok_subj = deref_or_any(subj.elem);
            err_subj = subj.sdecl->kind == VELO_AST_SUM_DECL
                           ? sum_type(subj.sdecl)
                           : (type_t){.kind = TY_STRUCT, .sdecl = subj.sdecl};
            const velo_ast_node_t *v =
                eu_uncovered_variant(tc, subj, node, node->items.count);
            if (v != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "matching a fallible result (%s) must handle "
                        "every error type; '%.*s' has no UNCONDITIONAL "
                        "arm (a guard, refinement or literal field can "
                        "fail)",
                        tn(subj), (int)v->text_len, v->text);
            }
        }
        /* Arms are mutually exclusive, and none may match (fall-through):
         * check each from the entry state, folding the LIVE exits together
         * (an arm whose body always diverges — stmt_diverts —
         * never reaches the join and is left out of the fold entirely, the
         * same reasoning as the IF case above), then merge against the
         * entry itself. */
        sym_snap_t entry;
        sym_snap(tc, &entry);
        /* A guard runs BEFORE its arm is chosen and
         * may fail, so arm i is entered from the match entry joined with the
         * post-guard state of every earlier guarded arm, and so is the
         * no-match path. `gate` is that running join (entry.nsyms names
         * only: an earlier arm's captures are not the next arm's). */
        sym_snap_t gate;
        sym_snap(tc, &gate);
        sym_snap_t acc = {NULL, 0};
        bool have_acc = false;
        /* the arms a generic CLONE's concrete struct subject can
         * never match, folded away below. */
        bool *dead_arm = NULL;
        size_t n_dead = 0;
        for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
            const velo_ast_node_t *arm = node->items.items[i]; /* MATCH_CASE */
            sym_restore(tc, &gate);
            type_t arm_subj = subj;
            bool err_arm = false;
            if (subj_is_eu) {
                const velo_ast_node_t *pt = arm->a;
                bool is_err_arm = eu_pattern_names_variant(tc, subj, pt);
                if (pt != NULL && pt->aux == VELO_AST_PAT_OR) {
                    /* An or of error variants is an error arm; one that
                     * mixes in an ok-half alternative matches neither half
                     * alone. */
                    size_t nerr = 0;
                    for (size_t ki = 0; ki < pt->items.count; ki++) {
                        nerr += eu_pattern_names_variant(tc, subj,
                                                         pt->items.items[ki]);
                    }
                    if (nerr != 0 && nerr != pt->items.count) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, pt,
                                "an or-pattern over a fallible result (%s) "
                                "names only error types or only ok values, "
                                "not both",
                                tn(subj));
                        break;
                    }
                    is_err_arm = nerr != 0;
                }
                arm_subj = is_err_arm ? err_subj : ok_subj;
                err_arm = is_err_arm;
            }
            /* what the arm's captures inherit, set right
             * before each check_pattern (an arm body's own match overwrites
             * it): the subject, a nested capture one level deeper each. */
            tc->match_subject = node->a;
            tc->match_subject_sum = subj.kind == TY_SUM;
            tc->match_depth = 0;
            /* A value sub-pattern on an optional becomes a guard
             * (tc_opt_value_capture). Not in an error arm: the coverage rule
             * above counted it unconditional, which a guard is not. */
            tc->opt_guard_ok = !err_arm;
            tc->opt_guard = NULL;
            if (subj_opt) {
                bool proved = false;
                for (size_t pi = 0; pi < i && !proved; pi++) {
                    proved = tc_match_arm_takes_none(node->items.items[pi]);
                }
                tc_opt_or_none_rewrite(tc, subj, (velo_ast_node_t *)arm,
                                       proved);
                bool unwraps = tc_optional_arm_unwraps(arm->a, proved);
                if (subj_id != NULL && (proved || unwraps)) {
                    sym_set_present(tc, subj_id->text, subj_id->text_len, true);
                }
                check_optional_arm_pattern(tc, subj, arm->a, proved);
                if (unwraps) {
                    arm_subj = payload;
                }
            } else if (subj_is_eu && arm_subj.kind == TY_OPTIONAL &&
                       arm->a != NULL && arm->a->aux != VELO_AST_PAT_WILDCARD &&
                       arm->a->aux != VELO_AST_PAT_CAPTURE) {
                /* A capture of the ok half matches an error value too, so the
                 * guard form is sound only once every error has its arm. */
                tc->opt_guard_ok =
                    eu_uncovered_variant(tc, subj, node, i) == NULL;
                if (!tc_opt_value_capture(tc, arm_subj,
                                          (velo_ast_node_t *)arm->a)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arm->a,
                            "a pattern on the `%s` ok value of `%s` is a "
                            "literal or None after every error's arm, else "
                            "capture it (`case v:`) and match `v`",
                            tn(arm_subj), tn(subj));
                }
            } else {
                tc->err_variant_arm = err_arm && arm_subj.kind == TY_STRUCT;
                check_pattern(tc, arm_subj, arm->a);
                tc->err_variant_arm = false;
                if (subj_is_eu && !err_arm && arm_subj.kind == TY_OPTIONAL &&
                    !tc->failed && arm->a->aux == VELO_AST_PAT_CAPTURE &&
                    arm->a->a == NULL) {
                    /* A capture of the ok half after an unguarded
                     * `case None:` holds a present value: its reads are the
                     * payload, as a proved-present local's are. */
                    for (size_t pi = 0; pi < i; pi++) {
                        if (tc_match_arm_takes_none(node->items.items[pi])) {
                            sym_set_present(tc, arm->a->text, arm->a->text_len,
                                            true);
                            break;
                        }
                    }
                }
            }
            tc->opt_guard_ok = false;
            velo_ast_node_t *opt_guard = tc->opt_guard;
            tc->opt_guard = NULL;
            if (!tc->failed && match_arm_dead_in_clone(tc, arm_subj, arm)) {
                /* Checked as written (its guard and body are the same text
                 * every clone shares, and every error they raise is raised
                 * today), but it joins no state: the arm is removed after
                 * the loop. */
                if (dead_arm == NULL) {
                    dead_arm = (bool *)calloc(node->items.count, sizeof(bool));
                    if (dead_arm == NULL) {
                        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node,
                                "out of memory");
                        break;
                    }
                }
                dead_arm[i] = true;
                n_dead++;
                velo_ast_free(opt_guard);
                if (arm->b != NULL) {
                    require_bool_cond(tc, check_expr(tc, arm->b), arm->b,
                                      "a match guard");
                    if (!tc->failed) {
                        tc_narrow_cond(tc, arm->b, true);
                    }
                }
                check_block(tc, arm->c);
                unrefine_arm_bindings(tc, arm->a, entry.nsyms);
                sym_restore(tc, &gate);
                continue;
            }
            if (!tc->failed) {
                fold_dead_or_alts(tc, arm_subj, (velo_ast_node_t *)arm);
            }
            if (arm->a != NULL && arm->a->aux == VELO_AST_PAT_CAPTURE) {
                /* `match connect(...): case c:` — a top-level
                 * capture owns its handle iff the SUBJECT minted it. */
                sym_set_owns_handle(tc, arm->a->text, arm->a->text_len,
                                    handle_expr_owns(tc, node->a));
            }
            /* THE USER'S GUARD IS CHECKED FIRST, ON ITS OWN, so that its
             * diagnostic names what the user wrote. Checked after the splice
             * instead, `case Pos as p if p:` reported "an 'and'/'or' operand
             * must be a bool" — true of the desugaring, and about an `and`
             * that appears in no source file. */
            sym_snap_t pre_guard = {NULL, 0};
            if (arm->b != NULL) {
                sym_snap(tc, &pre_guard);
                type_t gty = check_expr(tc, arm->b);
                require_bool_cond(tc, gty, arm->b, "a match guard");
            }
            /* A refinement pattern's predicate becomes part of this arm's
             * GUARD, and only AFTER check_pattern has bound the name it is
             * substituted with — the predicate reads it. Both backends then
             * lower an ordinary guarded capture arm, which is the whole point
             * of the desugaring. */
            bool spliced = false;
            if (opt_guard != NULL) {
                /* The value pattern's tests run before the user's guard. */
                velo_ast_node_t *a = (velo_ast_node_t *)arm;
                a->b = a->b == NULL ? opt_guard
                                    : tc_join_guard(tc, opt_guard, a->b);
                spliced = true;
            }
            if (!tc->failed) {
                spliced |= splice_refine_guard(tc, (velo_ast_node_t *)arm->a,
                                               (velo_ast_node_t *)arm);
            }
            /* The CONJUNCTION the splice built is a new expression and needs
             * its own type; only a spliced arm has one (see the return). */
            if (spliced && !tc->failed) {
                /* The conjunction contains the user's guard again: check it
                 * from the pre-guard state, or the guard's move fires twice. */
                if (pre_guard.syms != NULL) {
                    sym_restore(tc, &pre_guard);
                }
                require_bool_cond(tc, check_expr(tc, arm->b), arm->b,
                                  "a match guard");
            }
            sym_snap_free(&pre_guard);
            if (arm->b != NULL && !tc->failed) {
                /* The guard may have failed: fold its post state into the
                 * gate of the arms after this one, then go on with the
                 * arm's own post-guard state. */
                sym_snap_t post;
                sym_snap(tc, &post);
                int post_n = post.nsyms;
                if (post.nsyms > entry.nsyms) {
                    post.nsyms = entry.nsyms;
                }
                sym_restore(tc, &gate);
                sym_merge(tc, &post, entry.nsyms);
                sym_snap_free(&gate);
                sym_snap(tc, &gate);
                post.nsyms = post_n;
                sym_restore(tc, &post);
                sym_snap_free(&post);
            }
            if (arm->b != NULL && !tc->failed) {
                /* The arm runs only when its guard held: a None test there
                 * proves what the same test proves in an `if`. */
                tc_narrow_cond(tc, arm->b, true);
            }
            check_block(tc, arm->c);
            /* The narrowing dies with its arm — a capture escapes into the
             * flat scope, and a REFINED one must not take its proof along. */
            unrefine_arm_bindings(tc, arm->a, entry.nsyms);
            if (!block_diverts(tc, arm->c)) {
                if (have_acc) {
                    sym_merge(tc, &acc, entry.nsyms);
                    sym_snap_free(&acc);
                }
                sym_snap(tc, &acc);
                have_acc = true;
            }
        }
        /* An or-pattern is judged once its own alternatives were checked,
         * so their diagnostics come first. */
        if (!tc->failed) {
            (void)refuse_early_irrefutable(tc, node, subj, subj_is_eu, true);
        }
        if (dead_arm != NULL && !tc->failed) {
            fold_dead_match_arms(tc, (velo_ast_node_t *)node, dead_arm, n_dead);
        }
        free(dead_arm);
        if (have_acc) {
            /* Restore the live-only fold: if the LAST arm processed above
             * diverged, tc->syms currently holds ITS (discarded) exit
             * state, not the fold of the live arms before it. If the last
             * arm was live this is a no-op (acc already equals tc->syms). */
            sym_restore(tc, &acc);
            /* fold in the "no arm matched" entry state ONLY when
             * the match is not already provably TOTAL (match_is_total) — a
             * total match's entry fall-through is unreachable, and merging
             * it anyway would flag a name every live arm agrees on as
             * maybe_unassigned for no reason (the entry-vs-live-fold merge
             * cannot otherwise tell "every arm assigns it" apart from "some
             * arm might not run"). A non-total match still needs it: the
             * fall-through IS a real, reachable path there. */
            if (!match_is_total(node)) {
                sym_merge(tc, &gate, entry.nsyms);
            }
        } else {
            /* Every arm diverges: the only live path is "no arm matched". */
            sym_restore(tc, &gate);
        }
        sym_snap_free(&gate);
        sym_snap_free(&entry);
        if (have_acc) {
            sym_snap_free(&acc);
        }
        return;
    }
    case VELO_AST_PASS:
        return; /* does nothing, deliberately — nothing to check */
    case VELO_AST_DEL:
        check_del(tc, node);
        return;
    case VELO_AST_CANCEL:
        /* `d.cancel()` must name the INNERMOST open Domain — the same
         * shadowing rule the VM compiler enforces, now in the ONE checker
         * both backends run (natively this was silently accepted; the VM
         * arm is defence-in-depth for the checker-less path). Outside any
         * Domain is rejected here too, with the VM's own
         * code and message. Same code and message substring
         * as the VM's, so its error pin holds wherever the refusal now
         * fires first. */
        if (tc->n_domains == 0) {
            tc_fail(tc, VELO_ERROR_LANG_RUNTIME, node,
                    "cancel is only allowed inside a Domain block");
            return;
        }
        if ((node->text_len != tc->domains[tc->n_domains - 1].len ||
             memcmp(node->text, tc->domains[tc->n_domains - 1].name,
                    node->text_len) != 0)) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                    "cancel refers to an unknown domain '%.*s'",
                    (int)node->text_len, node->text);
        }
        return;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        if (node->text == NULL) {
            /* Unlabeled: targets the
             * innermost enclosing loop by depth alone. */
            if (tc->n_loops == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "'%s' outside a loop",
                        node->kind == VELO_AST_BREAK ? "break" : "continue");
                return;
            }
            /* an unlabeled break/continue targets the
             * innermost loop; if that is the parallel loop itself, reject — a
             * jump out of a parallel-for body is ill-defined once the children
             * are spawned. (A break inside a nested PLAIN loop targets that
             * plain loop, not the parallel one, and is fine.) */
            if (tc->loops[tc->n_loops - 1].is_parallel) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%s' cannot leave a parallel for: the iterations run "
                        "concurrently",
                        node->kind == VELO_AST_BREAK ? "break" : "continue");
                return;
            }
            if (tc->in_defer && tc->n_loops <= tc->defer_loop_depth) {
                /* Backlog A defer body is emitted at EVERY exit edge of
                 * its scope, so a break that leaves the body has no stable
                 * target — "which loop" depends on which edge the emission
                 * happened to be for. That is the same circularity the
                 * return/fail/`!` ban above rests on, and unbanned it
                 * CRASHED the compiler rather than miscompiling: the
                 * break's own exit-defer range still contains the defer
                 * being emitted, so it re-emitted itself until the C stack
                 * overflowed.
                 *
                 * Keyed on the loop depth at defer-body entry, not on
                 * in_defer alone: a loop the defer body opens ITSELF is
                 * ordinary, and its break targets it and stays inside. */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%s' inside a defer body: a defer runs AT an exit, "
                        "so it cannot introduce one (a loop opened inside "
                        "the body is fine)",
                        node->kind == VELO_AST_BREAK ? "break" : "continue");
            }
            flow_loop_edge_record(tc, tc->loops[tc->n_loops - 1].edges,
                                  node->kind == VELO_AST_BREAK);
            flow_exit(tc, TC_EXIT_JUMP, tc->n_loops - 1, node);
            return;
        }
        /* Named target: resolve against the LOOP STACK,
         * innermost first — a label is visible to the whole lexical reach
         * below where it was introduced, never outward or sideways (§2.2 of
         * docs/named-loops.md). Labels mint no binding, so there is nothing
         * to look up in the symbol table — only this stack. */
        {
            int ti = -1;
            for (int i = tc->n_loops - 1; i >= 0; i--) {
                if (tc->loops[i].label != NULL &&
                    tc->loops[i].label_len == node->text_len &&
                    memcmp(tc->loops[i].label, node->text, node->text_len) ==
                        0) {
                    ti = i;
                    break;
                }
            }
            if (ti < 0) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                        "'%.*s' is not an enclosing loop", (int)node->text_len,
                        node->text);
                return;
            }
            /* a named break/continue resolving to the
             * parallel loop leaves that loop — same ban as the unlabeled case
             * above. */
            if (tc->loops[ti].is_parallel) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%s %.*s' cannot leave a parallel for: the "
                        "iterations run concurrently",
                        node->kind == VELO_AST_BREAK ? "break" : "continue",
                        (int)node->text_len, node->text);
                return;
            }
            /* DEC-63-2(c): generalizes the unlabeled rule above
             * (`n_loops <= defer_loop_depth`) from "the loop I'm textually
             * inside" to "the loop I named" — legal only when the resolved
             * TARGET's own nesting depth (ti+1: loops[] is 0-based, and the
             * first loop pushed sits at depth 1) is strictly greater than
             * defer_loop_depth, i.e. the named loop was itself opened inside
             * the running defer body. */
            if (tc->in_defer && (ti + 1) <= tc->defer_loop_depth) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "'%s %.*s' inside a defer body: a defer runs AT an "
                        "exit, so it cannot introduce one (a loop opened "
                        "inside the body is fine)",
                        node->kind == VELO_AST_BREAK ? "break" : "continue",
                        (int)node->text_len, node->text);
            }
            /* the NAMED loop's merge, not the innermost's */
            flow_loop_edge_record(tc, tc->loops[ti].edges,
                                  node->kind == VELO_AST_BREAK);
            flow_exit(tc, TC_EXIT_JUMP, ti, node);
        }
        return;
    case VELO_AST_FOR:
        check_for_stmt(tc, node);
        return;
    case VELO_AST_SLEEP: {
        if (node->text != NULL &&
            sym_find(tc, node->text, node->text_len) != NULL) {
            /* a lowered `time.sleep(d)` (velo_ast_lower_time_sleep) */
            tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                    "the local '%.*s' hides the module qualifier of "
                    "`%.*s.sleep(...)`; rename the local",
                    (int)node->text_len, node->text, (int)node->text_len,
                    node->text);
            return;
        }
        type_t d = check_expr(tc, node->a);
        tc_refuse_size_as_duration(tc, node->a, "sleep");
        if (!tc->failed && d.kind != TY_ANY && d.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "sleep requires a duration, got %s", tn(d));
        }
        flow_park(tc, node); /* a cancel lands here */
        return;
    }
    case VELO_AST_WITH:
        if (node->a != NULL && velo_ast_with_deadline(node) == NULL) {
            (void)check_expr(tc, node->a); /* `Domain(None)`: no deadline */
        }
        if (velo_ast_with_deadline(node) != NULL) {
            /* `with Domain(50ms)` — the optional scope deadline. Checked
             * exactly like `sleep`'s duration: without this the expression
             * never reached the recording checker at all, so a non-literal one
             * (`Domain(n + m)`, `Domain(len(s))`) reached a backend with no
             * recorded static type — an internal-sounding diagnostic at best, a
             * miscompile at worst — and `Domain("hello")` only "failed" at
             * runtime because a heap pointer happens to exceed UINT32_MAX. */
            type_t dd = check_expr(tc, node->a);
            tc_refuse_size_as_duration(tc, node->a, "Domain");
            if (!tc->failed && dd.kind != TY_ANY && dd.kind != TY_INT) {
                /* Reported against the EXPRESSION, not the WITH: a `with`
                 * spans a whole block, so pointing at the keyword sends the
                 * reader to line 1 of the construct. (`sleep` reports against
                 * its node because a sleep IS one line.) */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->a,
                        "Domain requires a duration, got %s", tn(dd));
            }
            tc_check_domain_deadline_literal(tc, node->a);
        }
        if (node->c != NULL) {
            /* `isolate=<expr>`: a LITERAL, checked
             * here rather than left as a runtime value — containment is a
             * property of the CODE, so a non-literal (`isolate=flag`, a
             * variable) is refused with a positioned diagnostic rather than
             * accepted and given a branch on the crediting path no caller
             * needs. `parse_with` accepted any expression here on purpose
             * (DEC-CF-2 wants this to be a TYPE-CHECK diagnostic, not a
             * parse error), so the literal check lives here, mirroring
             * meta.c's `check_kwarg` bool-attribute arm
             * (`arg->a->kind != VELO_AST_BOOL`). Once validated, the value is
             * copied onto `flag` — the field both backends actually read
             * (ast.h's VELO_AST_WITH doc), the same "checker writes,
             * compiler reads" shape as VELO_AST_DEFER's `on_error_only` and
             * a coop FOR/WHILE's `is_coop`. check_expr runs first (so the
             * expression is recorded/typed like any other, and a malformed
             * one — an undeclared name, say — reports its OWN diagnostic
             * rather than the literal-only one below); the KIND check is
             * structural, not a type check, since `x == True` is bool-typed
             * but still not the literal this wants. */
            check_expr(tc, node->c);
            if (!tc->failed && node->c->kind != VELO_AST_BOOL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node->c,
                        "Domain's 'isolate' takes a literal True or False");
            } else if (!tc->failed) {
                ((velo_ast_node_t *)node)->flag = node->c->flag;
            }
        }
        if (node->items.count > 0) {
            tc_check_domain_memory(tc, (velo_ast_node_t *)node);
        }
        if (!tc->failed) {
            tc_check_domain_session(tc, (velo_ast_node_t *)node);
        }
        /* PUSH the scope name for the body: the name shadows any
         * enclosing one for the body's duration, exactly as the VM
         * compiler's stack does. On overflow FAIL with the VM's message
         * rather than walking the body UNPUSHED — unpushed, an inner
         * `inside dNN` resolves against the WRONG innermost (falsely
         * rejected, or worse falsely accepted). compiler.c records that
         * "the lexer refuses first" was once MEASURED false at a smaller
         * cap; a loud arm survives a cap change, a silent one does not. */
        if (tc->n_domains >=
            (int)(sizeof tc->domains / sizeof tc->domains[0])) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "more than %d nested Domain blocks",
                    (int)(sizeof tc->domains / sizeof tc->domains[0]));
            return;
        }
        tc->domains[tc->n_domains].name = node->text;
        tc->domains[tc->n_domains].len = node->text_len;
        tc->domains[tc->n_domains].isolate = node->c != NULL && node->flag;
        tc->domains[tc->n_domains].nsyms = tc->nsyms;
        tc->domains[tc->n_domains].body_depth = tc->block_depth + 1;
        tc->domains[tc->n_domains].n_loops = tc->n_loops;
        tc->domains[tc->n_domains].body = node->b;
        tc->n_domains++;
        check_block(tc, node->b);
        tc->n_domains--;
        if (!block_diverts(tc, node->b)) {
            /* the fall-through drain-join -- a cancel lands
             * there with the body's moves made (its own defers have run:
             * the plan's chain says which are still owed). */
            flow_park(tc, node);
        }
        return;
    case VELO_AST_TRANSACTION:
        /* The body runs to its commit at least once, so it is checked as a
         * plain block (a binding first assigned in it is assigned after
         * it); a re-run repeats it whole. */
        tc_check_transaction(tc, node);
        return;
    case VELO_AST_SELECT: {
        /* Arms are mutually exclusive (one fires per pass); fold their LIVE
         * exits like match arms (a diverging arm is left out of
         * the fold — see the MATCH case above). UNLIKE match, `select`'s
         * "no arm fired" fall-through is NEVER folded in: a select either
         * runs one of its arms or parks forever (a timeout-less select that
         * never fires never reaches the code after it at all) — there is no
         * third "fell through without firing" path the way an un-matched
         * `match` subject falls through. So the live-arm fold alone (which
         * still requires every arm to agree, exactly like a TOTAL match) is
         * the whole, correct answer; merging `entry` in as well would only
         * flag a name every arm assigns as maybe_unassigned for no reason —
         * precisely the false positive a single-arm `select_arm_body_local`
         * case measured. */
        /* The timeout duration is evaluated ONCE, before any arm fires
         * It is checked here, ahead of the
         * entry snapshot, so a move in it is in the state EVERY arm starts
         * from. */
        const velo_ast_node_t *timeout_arm = NULL;
        type_t timeout_ty = scalar(TY_ANY);
        for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
            const velo_ast_node_t *arm = node->items.items[i];
            if (arm->kind == VELO_AST_TIMEOUT && timeout_arm == NULL) {
                timeout_arm = arm;
                timeout_ty = check_expr(tc, arm->a);
                tc_refuse_size_as_duration(tc, arm->a, "timeout");
            }
        }
        sym_snap_t entry;
        sym_snap(tc, &entry);
        flow_park(tc, node); /* the one wait, before any arm */
        sym_snap_t acc = {NULL, 0};
        bool have_acc = false;
        for (size_t i = 0; i < node->items.count && !tc->failed; i++) {
            const velo_ast_node_t *arm = node->items.items[i];
            sym_restore(tc, &entry);
            if (arm->kind == VELO_AST_CASE) {
                type_t f = check_expr(tc, arm->a);
                /* A select case awaits a future whose element type must be
                 * STATICALLY KNOWN — same rule as `await` (VELO_AST_AWAIT
                 * above): a non-future, or a future with no tracked element
                 * (elem == NULL), is a type error, not a boxed `any`, so the
                 * bound case variable is never TY_ANY. (`f.kind == TY_ANY` is
                 * an already-poisoned operand — don't double-report.) */
                if (!tc->failed && f.kind != TY_ANY &&
                    (f.kind != TY_FUTURE || f.elem == NULL)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                            "a select case requires a future with a statically "
                            "known element type (the spawned task's return "
                            "type); got %s",
                            tn(f));
                } else if (!tc->failed && !select_operand_is_name(arm->a)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                            "a select case awaits a future NAME (bind it "
                            "first)");
                } else if (!tc->failed && f.kind == TY_FUTURE) {
                    /* the E6 REFUSE cells at any depth (the
                     * walk the spawn edge and `await` read). */
                    type_t hit;
                    if (tc_type_cross_refused(tc, *f.elem,
                                              VELO_LANG_CROSS_SELECT_CAPTURE,
                                              &hit, arm)) {
                        tc_cross_fail(tc, VELO_LANG_CROSS_SELECT_CAPTURE,
                                      *f.elem, hit, arm);
                    }
                }
                /* Bind the case variable to the awaited value's type (the
                 * future's element; the widened union under the fault view
                 * below), so its uses are statically typed. On the
                 * error path f.elem is NULL and this poison is inert (the check
                 * has already failed). */
                type_t bound = f.elem != NULL ? *f.elem : scalar(TY_ANY);
                if (arm->c != NULL && !tc->failed && f.kind == TY_FUTURE &&
                    f.elem != NULL) {
                    /* `case r = await h ! TaskFault:` binds the widened
                     * union, stamped on the TYPE node for both backends. */
                    bound = await_fault_view(tc, arm->c, f);
                    record_node_type(tc, arm->c, bound);
                }
                sym_define_at(tc, arm, arm->text, arm->text_len, bound, false,
                              false);
                check_block(tc, arm->b);
            } else if (arm->kind == VELO_AST_READABLE) {
                /* `case readable(<handle>):` fires when a read of
                 * a Socket or TlsConn would not block. Statically typed like
                 * every arm: the handle kind is decided HERE and recorded on
                 * the arm's `flag` (1 = TlsConn), the one fact both backends
                 * read to pick the readiness test (a TLS session can hold
                 * decrypted bytes the fd knows nothing about). The handle is
                 * a plain NAME: the select re-polls it on every
                 * wake, and a name is what both backends can re-read with no
                 * re-evaluation to agree on. */
                type_t h = check_expr(tc, arm->a);
                if (!tc->failed && h.kind != TY_ANY) {
                    bool is_tls =
                        tc_type_is_extern_handle(h, "velo_tls_conn_t *");
                    if (h.kind != TY_SOCKET && !is_tls) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a select readable arm takes a Socket or a "
                                "TlsConn, got %s",
                                tn(h));
                    } else if (!select_operand_is_name(arm->a)) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a select readable arm takes a variable name "
                                "(bind the %s to a local first)",
                                is_tls ? "TlsConn" : "Socket");
                    } else {
                        ((velo_ast_node_t *)arm)->flag = is_tls;
                    }
                }
                check_block(tc, arm->b);
            } else if (arm->kind == VELO_AST_RECV_ARM) {
                /* `case <name> = recv(<channel>):` binds the element type,
                 * as `recv` does. The channel is a plain NAME (re-polled on
                 * every wake, like a readable arm's handle). A request
                 * channel and a channel of channels are refused: the call
                 * bookkeeping and the received channel's hold have no
                 * select form yet. */
                type_t ch = check_expr(tc, arm->a);
                type_t bound = scalar(TY_ANY);
                if (!tc->failed && ch.kind != TY_ANY) {
                    type_t et = deref_or_any(ch.elem);
                    if (ch.kind != TY_CHAN) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a select recv arm takes a channel, got %s",
                                tn(ch));
                    } else if (!select_operand_is_name(arm->a)) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a select recv arm takes a variable name "
                                "(bind the channel to a local first)");
                    } else if (et.kind == TY_ANY) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a channel needs a concrete element type — "
                                "annotate it (Chan[int], Chan[str], "
                                "Chan[Point], …)");
                    } else if (ch.key != NULL) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a select recv arm cannot take a request "
                                "channel (one built for ask)");
                    } else if (et.kind == TY_CHAN) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                                "a select recv arm cannot take a channel of "
                                "channels yet");
                    } else if (chan_elem_boundary_ok(tc, et, arm)) {
                        /* stamped on the arm: both backends bind from it */
                        bound = et;
                        record_node_type(tc, arm, bound);
                    }
                }
                sym_define_at(tc, arm, arm->text, arm->text_len, bound, false,
                              false);
                check_block(tc, arm->b);
            } else { /* VELO_AST_TIMEOUT */
                /* The first timeout's duration was checked before the
                 * entry snapshot (above). */
                type_t d =
                    arm == timeout_arm ? timeout_ty : check_expr(tc, arm->a);
                tc_refuse_size_as_duration(tc, arm->a, "timeout");
                if (!tc->failed && d.kind != TY_ANY && d.kind != TY_INT) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, arm,
                            "timeout requires a duration, got %s", tn(d));
                }
                check_block(tc, arm->b);
            }
            if (!block_diverts(tc, arm->b)) {
                if (have_acc) {
                    sym_merge(tc, &acc, entry.nsyms);
                    sym_snap_free(&acc);
                }
                sym_snap(tc, &acc);
                have_acc = true;
            }
        }
        if (have_acc) {
            /* See the MATCH case above: restore the live-only fold in case
             * the LAST arm processed diverged (a no-op otherwise). No
             * merge against `entry` — see this case's opening comment. */
            sym_restore(tc, &acc);
        } else {
            /* Every arm diverges: the whole `select` diverges too (no arm
             * can be skipped — one of them must run, or the statement parks
             * forever), so there is no live state to keep; entry is as good
             * an answer as any for code that cannot be reached. */
            sym_restore(tc, &entry);
        }
        sym_snap_free(&entry);
        if (have_acc) {
            sym_snap_free(&acc);
        }
        return;
    }
    case VELO_AST_RAISE:
        /* A parse error since the removal (errors are values); reachable
         * only on a synthetic tree. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: 'raise' was removed (errors are values)");
        return;
    case VELO_AST_EXPR_STMT: {
        /* Type-check FIRST. A statement that does not TYPE is not "computed and
         * discarded" — it does not compile at all, and a note saying otherwise
         * beside the real error is noise that contradicts it. (A bare `nosuch`
         * is an unbound name; a bare `lambda q: q` can never infer `q`.) A bare
         * coroutine spawn statement is allowed here (fire-and-serve); the
         * one-shot flag lets check_expr_impl tell it apart from a used result.
         */
        if (domain_cancel_stmt(tc, node)) {
            return;
        }
        tc->coro_spawn_stmt_ok = true;
        type_t et = check_expr(tc, node->a);
        tc->coro_spawn_stmt_ok = false;
        if (tc->failed) {
            return;
        }
        /* THIS exact node is a parallel loop's recognized
         * TAIL slot-value expression — its value is not discarded, it fills
         * the loop's result slot, so the "no effect" note below would be
         * WRONG for it. Record the checked type for parallel_bind_result to
         * read back once check_block returns, and skip straight past every
         * dead-code note (none of them apply to a value that is used). */
        if (node == tc->parallel_tail_marker) {
            tc->parallel_tail_type = et;
            return;
        }
        /* An explicit discard `_ = e` (flag) says what it means: no note,
         * no silent-drop error. */
        if (node->flag) {
            return;
        }
        /* A fallible result (or a container of them) thrown away as a
         * statement would drop its failure unseen, on both backends. */
        if (type_renders_errunion(et)) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, node,
                "this statement throws away its result (%s) and any failure "
                "in it; use `!` to propagate it, `match` to handle it, "
                "or `_ = ...` to discard it",
                tn(et));
            return;
        }
        /* A spawned fallible task's handle thrown away: its `fail` is a
         * value on the future, which nothing reads. */
        if (type_holds_fallible_future(et)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    node->a->kind == VELO_AST_SPAWN
                        ? "this spawn throws away its task's result (%s) and "
                          "any failure in it; bind it and `await` or "
                          "`select` it, or write `_ = spawn ...` to discard "
                          "it"
                        : "this statement throws away a fallible task's "
                          "handle (%s) and any failure in it; `await` or "
                          "`select` it, or write `_ = ...` to discard it",
                    tn(et.kind == TY_FUTURE ? *et.elem : et));
            return;
        }
        const velo_ast_node_t *e = node->a;
        /* `x == 1` typed where `x = 1` was meant. NOT gated on the expression
         * being effect-free: this note's claim is only that the comparison's
         * RESULT IS DISCARDED, which holds whether or not the operands can
         * raise — and `p.x == 1` / `xs[i] == 1` are the shapes where the typo
         * is hardest to see. It does need a plausible assignment target on the
         * left, so `1 == 1` falls through to the general note rather than being
         * advised to assign to a literal. */
        if (e->kind == VELO_AST_BINARY && e->op == VELO_TOK_EQ &&
            is_assign_target(e->a)) {
            tc_note(tc, VELO_ERROR_LANG_TYPE, node,
                    "the result of this comparison is discarded — did you mean "
                    "'=' (assignment) rather than '=='?");
            return;
        }
        /* Otherwise: an expression that can do nothing — no effect, no raise —
         * is dead, its value computed and thrown away. `pass` is how a block is
         * left deliberately empty, so there is no reason to write one. */
        if (expr_is_effect_free(e)) {
            if (e->kind == VELO_AST_STRING && e->flag) {
                /* A hole-less f-string desugars to a plain STRING, so it
                 * arrives here indistinguishable from a written one — but its
                 * advice must differ: an f-string can never BE a docstring (a
                 * docstring is never evaluated, so there is nothing to
                 * interpolate), and telling its author to fold it into one
                 * would send them into a hard parse error. */
                tc_note(tc, VELO_ERROR_LANG_TYPE, node,
                        "this f-string statement does nothing; it interpolates "
                        "nothing, and an f-string cannot be a docstring");
            } else if (e->kind == VELO_AST_STRING) {
                /* Nearly always a mis-placed docstring, or a line of prose that
                 * drifted out of one (adjacent bare strings do NOT concatenate;
                 * a `"""…"""` docstring holds its own continuation lines). */
                tc_note(tc, VELO_ERROR_LANG_TYPE, node,
                        "this string statement does nothing; if it is meant as "
                        "documentation, fold it into the declaration's "
                        "\"\"\"...\"\"\" docstring, which must be its first "
                        "statement");
            } else {
                tc_note(tc, VELO_ERROR_LANG_TYPE, node,
                        "this expression statement has no effect: its value is "
                        "computed and discarded; use 'pass' for a deliberately "
                        "empty block");
            }
        }
        return;
    }

    default:
        return;
    }
}

static bool
defer_name_is_moved(const void *ctx, const char *name, uint32_t len)
{
    const sym_t *s = sym_find((tc_t *)ctx, name, len);
    return s != NULL && s->flow.moved;
}

/* A `defer:`/`errdefer:` body is checked at its
 * LEXICAL position (the VELO_AST_DEFER case in check_stmt), but it RUNS at
 * every exit from its enclosing block -- which may be AFTER a later
 * statement in that SAME block moves a Socket/File the defer body reads.
 * `close(c)` in a `defer:` written BEFORE `spawn handle(c) inside d`
 * type-checks clean at its own (pre-move) position and then FAULTS AT
 * RUNTIME on both backends (the defer's close hits the child's already-
 * moved socket). check_block's own end-of-block pass (below) re-walks
 * each of ITS OWN `defer:`/`errdefer:` bodies under that defer's EXIT
 * ACCUMULATOR -- the join of the state at every exit edge that left the
 * block after the defer was armed (a `return`, `fail`, `!`, a
 * `break`/`continue` past it) and at the fall-through -- and
 * calls this: narrowly, looking only for a moved-name IDENT read, never a
 * full re-typecheck, so it cannot double-report anything the lexical check
 * already settled. The lexical check stays: it is what catches a defer
 * written AFTER the move. */
static void
check_defer_reads_for_moved(tc_t *tc, const velo_ast_node_t *node)
{
    if (node == NULL || tc->failed) {
        return;
    }
    /* Resolved by binding, not spelling: see
     * flow_defer_moved_read. */
    const velo_ast_node_t *read =
        flow_defer_moved_read(node, defer_name_is_moved, tc);
    if (read != NULL) {
        const sym_t *s = sym_find(tc, read->text, read->text_len);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, read,
                "'%.*s' was moved into a spawned task at line %u and "
                "cannot be used again here (bind it again before use)",
                (int)read->text_len, read->text, s->flow.moved_line);
    }
}

/* The re-checks a defer body gets against its block's exit state: a moved
 * name read (above) and a frozen value mutated through a `mut` name
 * (tc_check_defer_frozen: `defer: m.append(9)` then `m = ys`). */
static void
check_defer_exit_state(tc_t *tc, const velo_ast_node_t *node, int arm_nsyms)
{
    check_defer_reads_for_moved(tc, node);
    tc_check_defer_frozen(tc, node, arm_nsyms);
}

static void
check_block_stmts(tc_t *tc, const velo_ast_node_t *block)
{
    if (block == NULL) {
        return;
    }
    size_t i = 0;
    while (i < block->items.count && !tc->failed) {
        const velo_ast_node_t *st = block->items.items[i];
        if (st->kind == VELO_AST_META_IF) {
            if (tc->quiet) {
                /* THE PROVISIONAL PASS MUST NEITHER MUTATE NOR GUESS.
                 *
                 * The return-inference fixpoint re-walks unannotated bodies
                 * with the type environment still INCOMPLETE — a
                 * forward-referenced task's return type is not inferred yet —
                 * so the arm this fold selects can be the wrong one. Two things
                 * follow, and BOTH bite:
                 *
                 * (1) It must not SPLICE, or the wrong guess becomes permanent
                 *     and the real pass can never re-decide.
                 * (2) It must not even WALK the guessed arm, because return
                 *     inference joins that arm's `return` into the signature —
                 *     and THE JOIN ONLY WIDENS. A dead arm returning `float`
                 *     would widen an `int` task to `float` and never retract,
                 * so the program's TYPE would depend on declaration order, with
                 *     the two backends disagreeing about the same source.
                 *
                 * So when the fold is undecidable ONLY because the environment
                 * is incomplete, fail closed: walk nothing, and mark the return
                 * unresolved. The task's inferred type then stays TY_ANY and
                 * the fixpoint comes back for another round — by which time the
                 * forward reference has a type and the fold is real. */
                tc->meta_undecidable = false;
                velo_ast_node_t *arm =
                    live_arm(tc, (velo_ast_node_t *)st); /* NULL: none taken */
                if (tc->meta_undecidable) {
                    tc->ret_unresolved = true;
                    i++;
                    continue;
                }
                check_block(tc, arm);
                i++;
                continue;
            }
            /* Expanded in place, so the loop does not advance: items[i] is now
             * the live arm's first statement, and it is checked like any other
             * — including a nested `@if`, which the next turn expands. */
            if (!expand_meta_if(tc, (velo_ast_node_t *)block, i)) {
                return;
            }
            continue;
        }
        if (st->kind == VELO_AST_META_FOR) {
            if (tc->quiet) {
                /* Same discipline as `@if` under the provisional pass: never
                 * mutate, never guess. `@for` cannot unroll here (a splice is
                 * permanent) and cannot resolve `@fields(T)` inside an abstract
                 * generic body — so it declines and marks the return
                 * unresolved. The real pass (or, for a generic, the per-clone
                 * monomorphization) unrolls it, where the fields are known; a
                 * task whose return is inferred THROUGH an `@for` must annotate
                 * it. */
                tc->ret_unresolved = true;
                i++;
                continue;
            }
            /* Unrolled in place, so the loop does not advance: items[i] is now
             * the first spliced statement — a nested `@if` / `@for` in the body
             * expands on the next turn, and each `@field(x, "name")` folds. */
            if (!expand_meta_for(tc, (velo_ast_node_t *)block, i)) {
                return;
            }
            continue;
        }
        if (st->kind == VELO_AST_META_QUOTE) {
            /* A bare `@quote:` in statement position — not the value of a
             * `@macro` task's `return` (DEC-MACRO-3). Unlike `@if`/`@for`,
             * which always fold before either backend sees one, this is a
             * genuine program error and must be refused with a diagnostic
             * that names the rule, not left to a backend's `internal:`
             * refusal arm (the checker-LESS compile path's, not this one). */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, st,
                    "'@quote' is only legal as a '@macro' task's 'return' "
                    "value (docs/macros-design.md DEC-MACRO-3)");
            return;
        }
        /* A MACRO INVOCATION IN STATEMENT POSITION (docs/macros-design.md,
         * macro system S2): `@name(args)` as a bare statement, where `name`
         * is not a known g_attrs attribute (DEC-MACRO-8's fall-through). The
         * cheap shape check happens here so an ordinary `foo(x, y)`
         * expression statement never pays the macro lookup; the real
         * decision (known attribute? visible `@macro` task? quiet pass?)
         * is try_expand_macro_stmt's. */
        if (st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
            st->a->kind == VELO_AST_META) {
            macro_stmt_outcome_t mr =
                try_expand_macro_stmt(tc, (velo_ast_node_t *)block, i);
            if (mr != VELO_MACRO_STMT_NOT_MACRO) {
                if (tc->failed) {
                    return;
                }
                if (mr == VELO_MACRO_STMT_SKIPPED) {
                    i++;
                }
                /* SPLICED: do not advance — items[i] is now the expansion's
                 * first statement (or its whole one, for an expression
                 * macro), checked like any other on the next turn, exactly
                 * as expand_meta_if/_for leave it. */
                continue;
            }
        }
        /* AN ARRAY COMPREHENSION'S SPLICE: `r: Array[F] = [...]` becomes a
         * pre-sized buffer and a fill loop before the binding is checked, so
         * no backend sees a comprehension typed as an Array. Not under
         * `quiet`: the provisional pass types the comprehension itself
         * (check_comprehension_expected). */
        if (!tc->quiet && acomp_let_shape(st)) {
            if (desugar_array_comprehension(tc, (velo_ast_node_t *)block, i) ==
                ACOMP_FAILED) {
                return;
            }
            continue;
        }
        /* `parallel for x in xs` over a List or Array reads `xs[k]` in the
         * index form the desugar below lowers. */
        if (!tc->quiet && st->kind == VELO_AST_FOR && st->is_parallel) {
            acomp_outcome_t po =
                pfor_container_desugar(tc, (velo_ast_node_t *)block, i);
            if (po == ACOMP_FAILED) {
                return;
            }
            if (po == ACOMP_SPLICED) {
                continue;
            }
        }
        /* An eligible List comprehension a binding or a `return` takes whole
         * is filled in place by the parallel rewrite (DEC-AUTOPAR-16). */
        velo_lang_type_kind_t par_elem = VELO_LT_NONE;
        velo_ast_node_t *lcomp = tc->quiet ? NULL : acomp_list_shape(st);
        if (lcomp != NULL && tc_par_seed_list(tc, lcomp, &par_elem)) {
            acomp_outcome_t lo = desugar_list_comprehension(
                tc, (velo_ast_node_t *)block, i, par_elem);
            if (lo == ACOMP_FAILED) {
                return;
            }
            if (lo == ACOMP_SPLICED) {
                continue;
            }
        }
        /* THE MUTATION CHECK POINT'S SPLICE. The
         * decision was made where the types are (check_assign_target); this
         * is the only place that can put a statement AFTER another one.
         *
         * NOT UNDER `quiet`, the same discipline `@if` states above: the
         * provisional return-inference pass must never MUTATE, because its
         * environment is incomplete and its answer can be wrong. It costs
         * nothing here — the check contributes no return type. */
        if (st->kind == VELO_AST_ASSIGN) {
            tc->pending_inv_sdecl = NULL;
            tc->pending_inv_base = NULL;
        }
        tc->next_for = NULL;
        check_stmt(tc, st);
        /* A `for` over a `__next__` struct, checked as a `for`, becomes its
         * `while` here (desugar_next_for); not under `quiet`, as above. */
        if (tc->next_for == st && !tc->failed && !tc->quiet) {
            tc->next_for = NULL;
            size_t before = block->items.count;
            if (!desugar_next_for(tc, (velo_ast_node_t *)block, i,
                                  tc->next_for_ends)) {
                return;
            }
            /* The body's notes were given by the `for` check: re-check the
             * spliced statements (a hidden binding, the `while`) silently. */
            size_t n = block->items.count - before + 1;
            bool saved_sn = tc->suppress_notes;
            tc->suppress_notes = true;
            for (size_t k = 0; k < n && !tc->failed; k++) {
                check_stmt(tc, block->items.items[i + k]);
            }
            tc->suppress_notes = saved_sn;
            if (tc->failed) {
                return;
            }
            i += n;
            continue;
        }
        if (i == 0) {
            check_unpack_source(tc, block);
        }
        if (i == 0 &&
            !splice_unpack_surplus_check(tc, (velo_ast_node_t *)block)) {
            return;
        }
        /* THE PARALLEL-FOR DESUGAR'S SPLICE. check_stmt just ran
         * the full parallel-for validation (the synchronous-body fence, the
         * mutation rule, the sized-iterable and tail-expression checks, and the
         * result binding) with the enclosing scope live; only now, on the
         * validated tree, is it sound to rewrite the loop into its Domain/spawn
         * desugar. This is the one place that can splice a statement AFTER
         * another, so — like the @if/invariant splices above — it lives here
         * and not in check_stmt (which cannot reach the parent block). NOT
         * under `quiet` (the provisional pass must never mutate) and only for
         * the shape the desugar handles; every other accepted `parallel
         * for` stays declined by both backends (an unsupported capture and
         * too many captures are refused below, not declined). The splice
         * consumes the `is_parallel` marker, so a later re-check sees an
         * ordinary desugar and never re-enters here.
         *
         * A body that CAPTURES an enclosing local does not force a decline
         * by itself: collect_pfor_captures classifies each
         * captured name; a capture of an unsupported kind, and more captures
         * than fit, are type errors at the loop. */
        if (!tc->failed && !tc->quiet && st->kind == VELO_AST_FOR &&
            st->is_parallel) {
            pfor_captures_t caps;
            collect_pfor_captures(tc, st, &caps);
            if (caps.overflow) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, st,
                        "a parallel for body captures more than %d outer "
                        "variables; pass fewer of them in (a struct can "
                        "carry several)",
                        PFOR_MAX_CAPTURES);
                return;
            }
            if (caps.bad_name != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, st,
                        "a parallel for body captures '%.*s' of type %s, "
                        "which a parallel for cannot yet capture; pass "
                        "an int, float, bool, str, a struct or a plain "
                        "container instead",
                        (int)caps.bad_len, caps.bad_name, tn(caps.bad_ty));
                return;
            }
            bool inferred = pfor_infer_result_type(tc, (velo_ast_node_t *)st);
            if (parallel_desugarable(tc, st)) {
                if (!desugar_parallel_for(tc, (velo_ast_node_t *)block, i,
                                          &caps)) {
                    return;
                }
                continue; /* re-check the spliced alloc + Domain block */
            }
            if (inferred) {
                pfor_drop_inferred_result((velo_ast_node_t *)st);
            }
        }
        if (tc->pending_inv_sdecl != NULL) {
            const velo_ast_node_t *sd = tc->pending_inv_sdecl;
            const velo_ast_node_t *base = tc->pending_inv_base;
            tc->pending_inv_sdecl = NULL;
            tc->pending_inv_base = NULL;
            /* A destructuring's field store re-tests after its last store
             * (unpack_inv_leave). */
            if (tc->unpack_inv != NULL && tc->unpack_inv->blk == block) {
                unpack_inv_record(tc, sd, base, st);
                if (tc->failed) {
                    return;
                }
                /* Already there: the same AST is checked twice (the VM
                 * oracle, then codegen) and monomorphization CLONES bodies,
                 * so a second splice is the ordinary case, not an exotic
                 * one. */
            } else if (!tc->failed && !tc->quiet &&
                       !(i + 1 < block->items.count &&
                         stmt_is_invariant_check(block->items.items[i + 1])) &&
                       !splice_invariant_check(tc, (velo_ast_node_t *)block, i,
                                               sd, base)) {
                return;
            }
        }
        i++;
    }
    if (!tc->failed && !tc->quiet) {
        /* Re-check THIS block's own
         * defer/errdefer bodies now that every statement in the block
         * (including a later spawn that might move a name the defer reads)
         * has been walked, against the join of every exit edge that left
         * the block after the defer was armed plus the fall-through
         * (the exit accumulator, flow_defer_check). See
         * check_defer_reads_for_moved's doc for the full argument. Only
         * this block's OWN defers (tc->defer_scope is this block's frame)
         * -- a nested block's defer is re-checked by that nested
         * check_block call's own pass, which is the block it actually arms
         * against (defer's arming is lexical, "any block depth"). LIFO, the
         * order they run in: each sees the stores the later-armed ones made
         * (flow_defer_check). */
        sym_snap_t later = {0};
        bool have_later = false;
        for (int di = tc->defer_scope != NULL ? tc->defer_scope->n - 1 : -1;
             di >= 0 && !tc->failed; di--) {
            flow_defer_check(tc, &tc->defer_scope->accs[di], &later,
                             &have_later, check_defer_exit_state);
        }
        sym_snap_free(&later);
    }
}

/* Check a statement block. A `defer` pin lives until the block
 * it was declared in ends: the defer has run by then, so the locals it read
 * may be retyped again. */
void
check_block(tc_t *tc, const velo_ast_node_t *block)
{
    tc_defer_scope_t ds = {.outer = tc->defer_scope};
    tc_unpack_inv_t ui;
    const velo_ast_node_t *outer_blk = NULL;
    bool own_ui = unpack_inv_enter(tc, block, &ui, &outer_blk);
    tc->defer_scope = &ds;
    tc->block_depth++;
    check_block_stmts(tc, block);
    if (own_ui) {
        /* The re-tests it appends are checked like the block's own
         * statements (the recording checker types every node). */
        size_t from = block->items.count;
        unpack_inv_leave(tc, (velo_ast_node_t *)block, &ui);
        for (size_t k = from; k < block->items.count && !tc->failed; k++) {
            check_stmt(tc, block->items.items[k]);
        }
    } else if (outer_blk != NULL) {
        tc->unpack_inv->blk = outer_blk;
    }
    flow_leave_scope(tc, tc->block_depth);
    tc->block_depth--;
    tc->defer_scope = ds.outer;
    flow_defer_scope_free(&ds);
}
