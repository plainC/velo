/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_stmt_loop.c
 * @brief Checker: the `for` statement and its loop-variable rule.
 *
 * check_for_stmt is check_stmt's VELO_AST_FOR arm (typecheck_stmt.c): the
 * iterable, the loop variables and their unpacking, `parallel for`, and the
 * rule that a loop variable is not written inside its loop. The seam is
 * typecheck_stmt_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_stmt_internal.h"

/* The loop-variable rule's one diagnostic: @p name (@p len bytes), a loop
 * variable of FOR @p node, is written inside the loop. */
static void
fail_loop_var_write(tc_t *tc, const velo_ast_node_t *node, const char *name,
                    uint32_t len)
{
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            "cannot change the loop variable '%.*s' inside the loop; it is "
            "immutable (re-bound each iteration)",
            (int)len, name);
}

/* The prefix of the temporary a destructuring FOR is retargeted to. */
#define FOR_UNPACK_MINT "funpack" VELO_MANGLE_JOINT_INTERNAL

/* Is @p text (@p len bytes) minted with @p prefix? */
static bool
name_has_prefix(const char *text, uint32_t len, const char *prefix)
{
    size_t plen = strlen(prefix);
    return len > plen && memcmp(text, prefix, plen) == 0;
}

/* The query of nested_target_written_visit: the body's statements from
 * @c from on are scanned for a write of each name a nested target's
 * destructuring block binds; the first one written lands in @c name. */
typedef struct {
    const velo_ast_node_t *body;
    size_t from;
    const char *name;
    uint32_t len;
} nested_target_q_t;

static velo_ast_visit_t
nested_target_written_visit(const velo_ast_node_t *n, void *ctx)
{
    nested_target_q_t *q = ctx;
    if (n->kind != VELO_AST_ASSIGN || n->a == NULL ||
        n->a->kind != VELO_AST_IDENT ||
        name_has_prefix(n->a->text, n->a->text_len, VELO_MANGLE_UNPACK_TEMP)) {
        return VELO_AST_VISIT_DESCEND;
    }
    for (size_t i = q->from; i < q->body->items.count; i++) {
        if (velo_ast_subtree_writes_name(q->body->items.items[i], n->a->text,
                                         n->a->text_len)) {
            q->name = n->a->text;
            q->len = n->a->text_len;
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does the CHECKED body of FOR @p node write one of its loop variables? The
 * scans before the body check see a statement macro unexpanded, so a
 * `@reset(i)` that assigns its place argument is found only here. After a
 * destructuring rewrite (the loop variable is the FOR_UNPACK_MINT temporary)
 * the body opens with `<target> = <mint>[i]` assigns: their targets are the
 * loop variables. A nested target list (`for (a, b), c`) is a minted
 * VELO_MANGLE_UNPACK_TEMP loop variable whose destructuring BLOCK the parser
 * put next: the names it binds are loop variables too. The scan starts after
 * all of these. @p dict_pair adds the key of a `for k, v in d`. Sets @p name
 * / @p len to the variable written. */
static bool
for_body_writes_loop_var(const velo_ast_node_t *node, bool dict_pair,
                         const char **name, uint32_t *len)
{
    const velo_ast_node_t *body = node->c;
    if (body == NULL) {
        return false;
    }
    const velo_ast_node_t *vars[TC_MAX_TUPLE_ARITY + 2];
    size_t nvars = 0;
    size_t first = 0;
    vars[nvars++] = node;
    if (dict_pair) {
        vars[nvars++] = node->items.items[0];
    }
    bool minted = name_has_prefix(node->text, node->text_len, FOR_UNPACK_MINT);
    while (minted && first < body->items.count &&
           nvars < sizeof vars / sizeof vars[0]) {
        const velo_ast_node_t *s = body->items.items[first];
        if (s->kind != VELO_AST_ASSIGN || s->a == NULL ||
            s->a->kind != VELO_AST_IDENT || s->b == NULL ||
            s->b->kind != VELO_AST_INDEX || s->b->a == NULL ||
            s->b->a->kind != VELO_AST_IDENT ||
            s->b->a->text_len != node->text_len ||
            memcmp(s->b->a->text, node->text, node->text_len) != 0) {
            break;
        }
        vars[nvars++] = s->a;
        first++;
    }
    size_t nested = 0;
    for (size_t v = 0; v < nvars; v++) {
        if (name_has_prefix(vars[v]->text, vars[v]->text_len,
                            VELO_MANGLE_UNPACK_TEMP)) {
            nested++;
        }
    }
    size_t blocks = first;
    while (nested > 0 && first < body->items.count &&
           body->items.items[first]->kind == VELO_AST_BLOCK) {
        first++;
        nested--;
    }
    for (size_t v = 0; v < nvars; v++) {
        for (size_t i = first; i < body->items.count; i++) {
            if (velo_ast_subtree_writes_name(
                    body->items.items[i], vars[v]->text, vars[v]->text_len)) {
                *name = vars[v]->text;
                *len = vars[v]->text_len;
                return true;
            }
        }
    }
    nested_target_q_t q = {body, first, NULL, 0};
    for (size_t b = blocks; b < first && q.name == NULL; b++) {
        (void)velo_ast_visit(body->items.items[b], nested_target_written_visit,
                             &q);
    }
    if (q.name != NULL) {
        *name = q.name;
        *len = q.len;
        return true;
    }
    return false;
}

/* The tuple/struct-element `for a, b in xs`: binds the targets for the
 * provisional pass, or rewrites the FOR into an ordinary one over a minted
 * loop variable with per-position reads prepended to its body. False when
 * the FOR is done (refused, or checked by the provisional pass). */
static bool
for_unpack_rewrite(tc_t *tc, const velo_ast_node_t *node, type_t elem)
{
    velo_ast_node_t *mnode = (velo_ast_node_t *)node;
    type_t pre = elem;
    if (tc->failed) {
        return false;
    }
    /* The loop-variable immutability rule covers EVERY original
     * target, checked BEFORE the rewrite retargets node->text to
     * the mint (afterwards the prepended assigns legitimately write
     * the names, so the check could never run) — and before the
     * quiet branch (tc_fail no-ops under quiet, one placement
     * serves both passes). */
    for (size_t i = 0; i < node->items.count + 1; i++) {
        const char *tnm = i == 0 ? node->text : node->items.items[i - 1]->text;
        uint32_t tln =
            i == 0 ? node->text_len : node->items.items[i - 1]->text_len;
        if (velo_ast_subtree_writes_name(node->c, tnm, tln)) {
            fail_loop_var_write(tc, node, tnm, tln);
            return false;
        }
    }
    /* a STRUCT element (declared field count
     * matching the target count, no `__getitem__`) is admitted
     * beside the heterogeneous TUPLE this fence already handled —
     * both are a positional unpack, and the rewrite below produces
     * the same `<tmp>[i]` shape for either, which then rides the
     * INDEX-site projection for the struct case. */
    bool struct_unpack = loop_unpack_is_struct(pre);
    size_t arity = struct_unpack ? pre.sdecl->items.count : pre.nelems;
    /* Unlike a tuple (arity capped at TC_MAX_TUPLE_ARITY at its own
     * construction sites — check_tuple_literal, the `Tuple[...]`
     * annotation parse — so `pre.nelems` above is already bounded), a
     * struct's declared FIELD COUNT has no such cap. The mint below
     * builds one target assign per position through the fixed
     * TC_MAX_TUPLE_ARITY-entry `pos_text[]` table, so a struct with
     * more fields than that must be refused HERE, before arity even
     * meets node->items.count + 1 — matching a mismatched count would
     * still reach that table out of bounds. */
    if (struct_unpack && arity > (size_t)TC_MAX_TUPLE_ARITY) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a struct with more than %d fields cannot be "
                "for-loop destructured (%s has %zu)",
                TC_MAX_TUPLE_ARITY, tn(pre), arity);
        return false;
    }
    if ((!struct_unpack && (pre.kind != TY_TUPLE || pre.elems == NULL)) ||
        arity != node->items.count + 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "cannot destructure %s into %zu loop variables (a "
                "dict yields key, value; a tuple element one "
                "variable per position)",
                tn(pre), node->items.count + 1);
        return false;
    }
    if (tc->quiet) {
        /* The provisional pass must not mutate the tree: bind the
         * targets at their positional types and check the body. */
        sym_snap_t qentry;
        sym_snap(tc, &qentry);
        sym_define_at(tc, node, node->text, node->text_len,
                      loop_unpack_pos_type(tc, node, pre, 0), false, false);
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *ex = node->items.items[i];
            sym_define_at(tc, ex, ex->text, ex->text_len,
                          loop_unpack_pos_type(tc, node, pre, i + 1), false,
                          false);
        }
        tc_loop_edges_t qedges = {.entry_nsyms = qentry.nsyms,
                                  .outer_depth = tc->block_depth};
        if (tc_loop_push(tc, node, &qedges)) {
            check_block(tc, node->c);
            tc_loop_pop(tc);
        }
        flow_loop_back_edge(tc, !block_diverts(tc, node->c), &qedges, &qentry);
        sym_merge(tc, &qentry, qentry.nsyms);
        flow_loop_edges_finish(tc, &qedges);
        sym_snap_free(&qentry);
        return false;
    }
    char nm[32];
    int nlen = snprintf(nm, sizeof nm, FOR_UNPACK_MINT "%u", tc->funpack_seq++);
    const char *tmp =
        velo_ast_own_text((velo_ast_node_t *)tc->program, nm, (size_t)nlen);
    if (tmp == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return false;
    }
    /* Build `<target_i> = <tmp>[i]` for target 0 (node->text) and
     * every extra target, then PREPEND them to the body block. */
    size_t ntg = node->items.count + 1;
    velo_ast_node_t *body = mnode->c;
    static const char *const pos_text[] = {"0",  "1",  "2",  "3", "4",  "5",
                                           "6",  "7",  "8",  "9", "10", "11",
                                           "12", "13", "14", "15"};
    /* ntg is bounded by arity, checked above against
     * TC_MAX_TUPLE_ARITY for BOTH shapes: a tuple's arity is capped
     * at its own construction sites (check_tuple_literal, the
     * `Tuple[...]` annotation parse), and a struct's field count is
     * capped by this fence's own explicit check just above (a
     * struct has no other bound on how many fields it may declare).
     */
    _Static_assert(TC_MAX_TUPLE_ARITY <= 16,
                   "pos_text[] must cover every tuple/struct-unpack "
                   "position");
    /* Append the per-position assigns, then rotate them to the
     * front (order preserved). */
    for (size_t i = 0; i < ntg; i++) {
        const char *tgt_text =
            i == 0 ? node->text : node->items.items[i - 1]->text;
        uint32_t tgt_len =
            i == 0 ? node->text_len : node->items.items[i - 1]->text_len;
        velo_ast_node_t *asg = derive_named(VELO_AST_ASSIGN, node, NULL, 0);
        velo_ast_node_t *tgt =
            derive_named(VELO_AST_IDENT, node, tgt_text, tgt_len);
        velo_ast_node_t *idx = derive_named(VELO_AST_INDEX, node, NULL, 0);
        velo_ast_node_t *base =
            derive_named(VELO_AST_IDENT, node, tmp, (uint32_t)nlen);
        velo_ast_node_t *posn = derive_named(VELO_AST_INT, node, pos_text[i],
                                             (uint32_t)strlen(pos_text[i]));
        if (asg == NULL || tgt == NULL || idx == NULL || base == NULL ||
            posn == NULL) {
            velo_ast_free(asg);
            velo_ast_free(tgt);
            velo_ast_free(idx);
            velo_ast_free(base);
            velo_ast_free(posn);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return false;
        }
        asg->op = VELO_TOK_ASSIGN;
        idx->a = base;
        idx->b = posn;
        asg->a = tgt;
        asg->b = idx;
        if (!ast_items_append(&body->items, asg)) {
            velo_ast_free(asg);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return false;
        }
    }
    /* Rotate the appended assigns to the FRONT (order preserved). */
    for (size_t i = 0; i < ntg; i++) {
        velo_ast_node_t *last = body->items.items[body->items.count - 1];
        memmove((void *)(body->items.items + 1),
                (const void *)body->items.items,
                (body->items.count - 1) * sizeof(velo_ast_node_t *));
        body->items.items[0] = last;
    }
    /* Retarget the loop var to the minted temp and drop the extra
     * targets — the FOR is now ordinary. */
    for (size_t i = 0; i < node->items.count; i++) {
        velo_ast_free(mnode->items.items[i]);
    }
    mnode->items.count = 0;
    mnode->text = tmp;
    mnode->text_len = (uint32_t)nlen;
    return true;
}

/* The `__next__` of a struct iterable @p it (a parking iterator), or NULL. */
static const velo_ast_node_t *
next_iter_method(type_t it)
{
    if (it.kind != TY_STRUCT || it.sdecl == NULL) {
        return NULL;
    }
    return method_lookup(it.sdecl, "__next__", 8);
}

/* The element a `for` over @p it binds through its `__next__` @p m, read off
 * the declared return as the quiet `__iter__` path does (no call is checked
 * here). @p ends: `-> T | None` ends on None (DEC-PT-11); then T may not
 * admit None itself, or None could not tell the end from an element. */
static type_t
next_iter_elem(tc_t *tc, const velo_ast_node_t *node, type_t it,
               const velo_ast_node_t *m, bool *ends)
{
    const velo_ast_node_t *ann = m->a;
    if (ann == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m, TC_NEXT_NEEDS_RETURN);
        return scalar(TY_ANY);
    }
    /* A named iterable is advanced through its name (desugar_next_for), so a
     * loop variable of the same name would hide it from the next call. */
    const velo_ast_node_t *src = node->b;
    for (size_t k = 0; src->kind == VELO_AST_IDENT && k <= node->items.count;
         k++) {
        const velo_ast_node_t *v = k == 0 ? node : node->items.items[k - 1];
        if (v->text != NULL && v->text_len == src->text_len &&
            memcmp(v->text, src->text, src->text_len) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, v,
                    "the loop variable '%.*s' hides the iterator the loop "
                    "advances; name it differently",
                    (int)src->text_len, src->text);
            return scalar(TY_ANY);
        }
    }
    *ends = ann->kind == VELO_AST_OPTIONAL_TYPE;
    /* As a method call's return: the method's module, its struct's type
     * parameters bound from the receiver (check_call_struct_method_bind). */
    tvar_binding_t *mb = tc_bindings_push(tc);
    if (mb == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    int mnb = struct_instance_bindings(&it, mb);
    uint16_t saved_mod = tc->cur_mod;
    const velo_ast_node_t *saved_scope = tc->tparam_scope;
    tc->cur_mod = m->mod_id;
    tc->tparam_scope = it.sdecl->c;
    type_t elem =
        subst(tc, ty_from_annotation(tc, *ends ? ann->a : ann), mb, mnb);
    tc->cur_mod = saved_mod;
    tc->tparam_scope = saved_scope;
    tc_bindings_pop(tc);
    if (*ends && (elem.kind == TY_OPTIONAL || elem.kind == TY_NONE)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.__next__' yields %s, which admits None, so a None "
                "cannot also end the loop; wrap the element in a struct",
                (int)it.sdecl->text_len, it.sdecl->text, tn(elem));
        return scalar(TY_ANY);
    }
    return elem;
}

/* The iterable of FOR @p node is advanced in place (desugar_next_for), so a
 * place must be mutable, named in the user's own terms before the desugar's
 * hidden names exist; and the body may not rebind the name the loop calls
 * through, which would redirect the loop. */
static bool
next_iter_place_ok(tc_t *tc, const velo_ast_node_t *node)
{
    const velo_ast_node_t *root = node->b;
    while (tc_chain_link(root)) {
        root = root->a;
    }
    if (root == NULL || root->kind != VELO_AST_IDENT) {
        return true;
    }
    check_mutation_root(tc, node->b, node);
    if (tc->failed) {
        return false;
    }
    if (node->b->kind == VELO_AST_IDENT &&
        velo_ast_subtree_writes_name(node->c, node->b->text,
                                     node->b->text_len)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "cannot rebind '%.*s' inside the for that advances it; "
                "loop over another name",
                (int)node->b->text_len, node->b->text);
        return false;
    }
    return true;
}

/* Is @p st the `mut <flag> = False` a loop's `else:` clause desugars
 * through (parser_stmt.c's wrap_loop_else)? */
static bool
is_loop_else_flag(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_LET && st->flag &&
           name_has_prefix(st->text, st->text_len, VELO_MANGLE_LOOP_ELSE_FLAG);
}

/* Insert @p node into @p block at @p at; frees it on OOM. */
static bool
next_insert(velo_ast_node_t *block, size_t at, velo_ast_node_t *node)
{
    if (node == NULL || !ast_items_append(&block->items, node)) {
        velo_ast_free(node);
        return false;
    }
    for (size_t i = block->items.count - 1; i > at; i--) {
        block->items.items[i] = block->items.items[i - 1];
    }
    block->items.items[at] = node;
    return true;
}

/* Mint `<prefix>___I___<seq>`, program-owned and lexer-unforgeable. */
static const char *
next_mint(tc_t *tc, const char *prefix, unsigned seq, uint32_t *len)
{
    char buf[48];
    int n = snprintf(buf, sizeof buf, "%s" VELO_MANGLE_JOINT_INTERNAL "%u",
                     prefix, seq);
    if (n <= 0 || (size_t)n >= sizeof buf) {
        return NULL;
    }
    *len = (uint32_t)n;
    return velo_ast_own_text((velo_ast_node_t *)tc->program, buf, (size_t)n);
}

/* An unannotated `[mut ]<name> = <init>`; frees @p init on OOM. */
static velo_ast_node_t *
next_bind(const velo_ast_node_t *at, const char *name, uint32_t len,
          velo_ast_node_t *init, bool is_mut)
{
    velo_ast_node_t *n =
        init != NULL ? derive_named(VELO_AST_LET, at, name, len) : NULL;
    if (n == NULL) {
        velo_ast_free(init);
        return NULL;
    }
    n->b = init;
    n->flag = is_mut;
    return n;
}

bool
desugar_next_for(tc_t *tc, velo_ast_node_t *block, size_t idx, bool ends)
{
    velo_ast_node_t *loop = block->items.items[idx];
    if (!ends && idx > 0 && idx + 1 < block->items.count &&
        is_loop_else_flag(block->items.items[idx - 1]) &&
        block->items.items[idx + 1]->kind == VELO_AST_IF) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, block->items.items[idx + 1],
                "this for never ends (its __next__ returns no None), so its "
                "else clause could never run");
        return false;
    }
    unsigned seq = tc->next_seq++;
    uint32_t n_len = 0;
    uint32_t it_len = 0;
    const char *n_name = next_mint(tc, "next", seq, &n_len);
    const char *dunder =
        velo_ast_own_text((velo_ast_node_t *)tc->program, "__next__", 8);
    /* DEC-PT-18 (a): a named iterable is advanced in place; any other is
     * evaluated once into a hidden `mut` local the loop owns. */
    bool named = loop->b->kind == VELO_AST_IDENT;
    const char *it_name =
        named ? loop->b->text : next_mint(tc, "nextit", seq, &it_len);
    if (named) {
        it_len = loop->b->text_len;
    }
    if (n_name == NULL || dunder == NULL || it_name == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    velo_ast_node_t *it_let = NULL;
    velo_ast_node_t *recv = NULL;
    if (named) {
        recv = loop->b;
    } else {
        recv = derive_ident(loop->b, it_name, it_len);
        it_let = next_bind(loop, it_name, it_len, loop->b, true);
        if (it_let == NULL) {
            loop->b = NULL;
            velo_ast_free(recv);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
    }
    loop->b = NULL;
    /* <n> = <it>.__next__(), at the iterable's position */
    velo_ast_node_t *call = derive_method_call(recv != NULL ? recv : loop, recv,
                                               dunder, 8, NULL, true);
    velo_ast_node_t *head[3] = {next_bind(loop, n_name, n_len, call, false),
                                NULL, NULL};
    size_t nhead = 1;
    if (ends) {
        /* if <n> is None: break */
        velo_ast_node_t *thenb = derive_node(VELO_AST_BLOCK, loop);
        if (!derive_stmt(thenb, derive_node(VELO_AST_BREAK, loop))) {
            velo_ast_free(thenb);
            thenb = NULL;
        }
        head[nhead++] = derive_if(loop,
                                  derive_bin(loop, VELO_TOK_EQ,
                                             derive_ident(loop, n_name, n_len),
                                             derive_node(VELO_AST_NONE, loop)),
                                  thenb, NULL, false);
    }
    /* <x> = <n>: immutable, as the for's own variable */
    head[nhead++] = next_bind(loop, loop->text, loop->text_len,
                              derive_ident(loop, n_name, n_len), false);
    velo_ast_node_t *body = loop->c;
    loop->c = NULL;
    bool ok = body != NULL;
    for (size_t h = nhead; h-- > 0;) {
        if (ok && head[h] != NULL) {
            ok = next_insert(body, 0, head[h]); /* frees it on failure */
        } else {
            ok = false;
            velo_ast_free(head[h]);
        }
    }
    velo_ast_node_t *truth = derive_node(VELO_AST_BOOL, loop);
    if (truth != NULL) {
        truth->flag = true;
    }
    velo_ast_node_t *wh = ok ? derive_while(loop, truth, body) : NULL;
    if (wh == NULL) {
        if (!ok) {
            velo_ast_free(truth);
            velo_ast_free(body);
        }
        velo_ast_free(it_let);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    wh->label = loop->label;
    wh->label_len = loop->label_len;
    wh->flag = loop->flag; /* `coop` */
    block->items.items[idx] = wh;
    tc_retire_node(tc, loop);
    if (it_let != NULL && !next_insert(block, idx, it_let)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, wh, "out of memory");
        return false;
    }
    return true;
}

void
check_for_stmt(tc_t *tc, const velo_ast_node_t *node)
{
    /* a parallel for's body must be synchronous;
     * report the offending construct before typing the loop. The mutation
     * rule fires DURING the body check below, off the parallel
     * entry tc_loop_push records. */
    if (node->is_parallel && !check_parallel_body_sync(tc, node, node->c)) {
        return;
    }
    /* (L-DEC-2): a bare `parallel for` (no result
     * binding) is rejected — the parser still accepts the shape (see
     * parse_stmt) so this is a friendly diagnostic rather than a parse
     * error. */
    if (node->is_parallel && node->result_name == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a parallel for must produce a result: `out = parallel "
                "for ...`");
        return;
    }
    /* `for m in E`: the enum's members, as their list literal. */
    const velo_ast_node_t *ied = enum_iterable_target(tc, node->b);
    if (ied != NULL &&
        !enum_iterable_rewrite(tc, &((velo_ast_node_t *)node)->b, ied)) {
        return;
    }
    type_t it = check_expr(tc, node->b); /* iterable */
    /* (L-DEC-3): the result is pre-allocated up
     * front, so the iterable's length must be known before the loop
     * runs. */
    if (node->is_parallel && !tc->failed && !parallel_iterable_is_sized(it)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a parallel for needs a sized iterable (range or a sized "
                "collection) so its result can be pre-allocated, not %s",
                tn(it));
        return;
    }
    /* the body's LAST statement is the slot value —
     * classified structurally now (its TYPE is captured later, once
     * check_block reaches it for real, in the tc_loop_push block below). */
    const velo_ast_node_t *parallel_tail =
        node->is_parallel ? parallel_tail_check(tc, node, node->c) : NULL;
    if (node->is_parallel && !tc->failed && parallel_tail == NULL) {
        return;
    }
    /* Multi-target `for k, v in d` / `for a, b in xs` (extra targets in
     * items). Two meanings, decided HERE (the parser cannot see types):
     * a DICT binds key+value from the entry the iteration already stands
     * on (both backends taught — the desugar `v = d[k]` would be O(1) on
     * the VM but a LINEAR find in C, a complexity divergence); a
     * TUPLE-element sequence REWRITES to a minted single loop var with
     * per-position reads prepended to the body — the checker's constant
     * -index typing then types each target for free and NO backend sees
     * a new construct. The rewrite happens once; a later re-check of the
     * shared tree finds an ordinary FOR. */
    /* The element type is computed ONCE for every path below:
     * iter_elem_via_dunder is not a pure query (a struct iterable's slot
     * is REWRITTEN to a recv.__iter__() call), so a second call on the
     * same slot double-wraps it — `x.__iter__().__iter__()`. */
    const velo_ast_node_t *next_m = next_iter_method(it);
    bool next_ends = false;
    type_t elem = next_m != NULL
                      ? next_iter_elem(tc, node, it, next_m, &next_ends)
                      : iter_elem_via_dunder(tc, &((velo_ast_node_t *)node)->b,
                                             it, node, "'for … in' requires",
                                             /*allow_chan=*/true);
    if (tc->failed || (next_m != NULL && !next_iter_place_ok(tc, node))) {
        return;
    }
    if (node->items.count > 0 && !tc->failed && it.kind != TY_DICT &&
        !for_unpack_rewrite(tc, node, elem)) {
        return;
    }
    bool dict_pair = node->items.count > 0 && it.kind == TY_DICT;
    if (dict_pair && node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a dict destructures into exactly two loop variables "
                "(key, value)");
        return;
    }
    /* `elem` (computed once, above): the loop var binds the iterable's
     * FULL element type — a `List[Point]` binds a Point, a
     * `List[List[int]]` a `List[int]`; a range/string yields int/str; a
     * set its element; a dict its KEY. (A `for v: T` element annotation
     * isn't enforced yet.) After the tuple-sequence rewrite, node->text
     * is the mint and `elem` is the tuple — exactly what it binds. */
    /* The loop variable is IMMUTABLE: it is re-bound to the next element
     * every iteration, so reassigning it inside the body is a no-op that
     * misleads (and a `coop for` uses it as the persisted native cursor,
     * which such a write would desync). Reject it on both backends. A
     * future `for mut <v> in …` would opt into a mutable loop var (not
     * supported yet). */
    if (!tc->failed &&
        velo_ast_subtree_writes_name(node->c, node->text, node->text_len)) {
        fail_loop_var_write(tc, node, node->text, node->text_len);
        return;
    }
    if (dict_pair && !tc->failed &&
        velo_ast_subtree_writes_name(node->c, node->items.items[0]->text,
                                     node->items.items[0]->text_len)) {
        fail_loop_var_write(tc, node, node->items.items[0]->text,
                            node->items.items[0]->text_len);
        return;
    }
    /* The loop (var binding included) may run zero times: snapshot before
     * the loop-var define, merge the body's exit against the entry — a
     * pre-existing same-named local of another type is poisoned past the
     * loop rather than silently retyped. */
    sym_snap_t entry;
    sym_snap(tc, &entry);
    /* iterating a Set or a Dict reads its keys out */
    tc_key_readout(tc, node->b, it, 1, false);
    tc_frozen_t lf = for_var_frozen(tc, node, elem);
    tc_frozen_t lv =
        dict_pair ? for_pair_value_frozen(tc, node, deref_or_any(it.elem)) : lf;
    sym_define_at(tc, node, node->text, node->text_len, elem, false, false);
    for_var_set_frozen(tc, lf, node->text, node->text_len, elem);
    /* Stamp the LOOP VAR's type on the FOR node itself. Unlike the pair
     * form's value target below, a single loop variable has no node of its
     * own — its name lives in the FOR node's `text` — so this is the only
     * place its type can be recorded. The VM's compiler reads it for the
     * chunk's locals debug table; without it that consumer would have to
     * re-derive the element type from the iterable, which is a rule the
     * checker already owns (`elem`, computed above). */
    record_node_type(tc, node, elem);
    if (dict_pair) {
        sym_define_at(tc, node->items.items[0], node->items.items[0]->text,
                      node->items.items[0]->text_len, deref_or_any(it.elem),
                      false, false);
        for_var_set_frozen(tc, lv, node->items.items[0]->text,
                           node->items.items[0]->text_len,
                           deref_or_any(it.elem));
        /* Stamp the value target's node too: the C backend classifies
         * the binding from this rtype (the target is a binding site the
         * symbol table alone cannot surface to it). */
        record_node_type(tc, node->items.items[0], deref_or_any(it.elem));
    }
    /* the body's break/continue edges (see tc_loop_edges_t) */
    tc_loop_edges_t edges = {.entry_nsyms = entry.nsyms,
                             .outer_depth = tc->block_depth};
    int pf_boundary = -1; /* pass-1's parallel boundary */
    if (tc_loop_push(tc, node, &edges)) {
        pf_boundary = tc->loops[tc->n_loops - 1].boundary;
        /* arm the tail marker for exactly this
         * (pass-1) check_block call — check_stmt's EXPR_STMT case reads
         * it to recognize the one statement that fills the result slot.
         * The divergent re-check below runs under suppress_notes, which
         * alone silences the note the marker exists to skip, so it is not
         * re-armed there. */
        const velo_ast_node_t *saved_tail_marker = tc->parallel_tail_marker;
        tc->parallel_tail_marker = parallel_tail;
        check_block(tc, node->c);
        tc->parallel_tail_marker = saved_tail_marker;
        tc_loop_pop(tc);
        const char *wn = NULL;
        uint32_t wl = 0;
        if (!tc->failed && !tc->quiet &&
            for_body_writes_loop_var(node, dict_pair, &wn, &wl)) {
            fail_loop_var_write(tc, node, wn, wl);
        }
        /* The synchronous-body fence ran before the check too: a
         * statement macro may have expanded into a parking construct. */
        if (!tc->failed && !tc->quiet && node->is_parallel) {
            (void)check_parallel_body_sync(tc, node, node->c);
        }
        /* Resolve & bind the result NOW — before the back-edge snapshot
         * below, so a name added here threads through sym_merge exactly
         * like the loop var does (see its doc). Reading
         * tc->parallel_tail_type here requires the tail to have actually
         * been checked, which the marker above just ensured. */
        if (!tc->failed && node->is_parallel) {
            parallel_bind_result(tc, node, node->result_name,
                                 node->result_name_len, node->result_type);
        }
    }
    /* The back-edge fixpoint, as in WHILE — but each re-check pass
     * re-defines the loop var AFTER the merge (for_recheck): the header
     * re-initializes it every iteration, so it must never carry
     * back-edge poison into the body. */
    if (!tc->failed) {
        tc_loop_repass_t rp = {.node = node,
                               .body = node->c,
                               .edges = &edges,
                               .pf_boundary = pf_boundary,
                               .elem = elem,
                               .dict_pair = dict_pair};
        if (dict_pair) {
            rp.pair_elem = deref_or_any(it.elem);
        }
        tc_loop_fix_t fx = {.loop = node,
                            .edges = &edges,
                            .entry = &entry,
                            .body_falls_through = !block_diverts(tc, node->c),
                            .recheck = for_recheck,
                            .ctx = &rp};
        flow_loop_fixpoint(tc, &fx);
    }
    sym_merge(tc, &entry, entry.nsyms);
    flow_loop_edges_finish(tc, &edges); /* + every `break` edge */
    sym_snap_free(&entry);
    /* a `parallel for`'s RESULT binding (`out = parallel
     * for ...`) is DEFINITELY assigned once this statement completes,
     * regardless of how many iterations ran — the pre-allocated
     * Array[T]/Tensor[T, …] is created unconditionally by the desugar
     * (docs/parallel-for.md §10.2, "allocated once, up front"), unlike
     * an ordinary loop-BODY local, which genuinely may never run. But
     * parallel_bind_result defines it the same way any other body-local
     * is defined (sym_define, inside the pass-1 body-check window), so
     * it rode through the SAME merge-against-entry logic above and came
     * out flagged maybe_unassigned — a false positive the ordinary
     * merge cannot tell apart from a true loop-body-only binding
     * without this explicit correction. Declined shapes (an inferred
     * result the desugar does not yet handle) still bind the name here
     * the same way and are just as definite; only the DESUGAR, not this
     * definiteness fact, depends on which shape it is. */
    if (node->is_parallel && node->result_name != NULL) {
        sym_t *res = sym_find(tc, node->result_name, node->result_name_len);
        if (res != NULL) {
            res->flow.maybe_unassigned = false;
        }
    }
    /* Checked as a `for`, so its diagnostics are the for's own; check_block
     * now desugars it (desugar_next_for). */
    if (next_m != NULL && !tc->failed) {
        tc->next_for = node;
        tc->next_for_ends = next_ends;
    }
}
