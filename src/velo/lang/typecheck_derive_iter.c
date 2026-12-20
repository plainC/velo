/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_iter.c
 * @brief Checker: `@derive[iter]`, the derived object-graph traversal.
 *
 * The edge analysis over a struct's own-typed fields (and sum-typed ones
 * holding it) and the synthesis of the `__iter__` method (depth-first,
 * breadth-first and graph orders).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/meta.h"
#include "velo/lang/native.h" /* VELO_LANG_NATIVE_IDENTITY */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

/* ---- `@derive[iter]`: a derived object-graph traversal --------------------
 *
 * The lexemes a synthesized `__iter__` body is spelled from, interned once on
 * the program's pool. The locals are ordinary names (`acc`, `stack`, …) and
 * need no mangling: the body is synthesized WHOLE into a method whose only
 * other name is `self`, so there is no user code in the scope to collide with
 * (fields are only ever reached as `self.f` / `cur.f`, never bare).
 */
typedef struct {
    const char *self;   /* "self" */
    const char *acc;    /* "acc"    — the visit accumulator */
    const char *stack;  /* "stack"  — the explicit traversal stack */
    const char *sp;     /* "sp"     — its live depth */
    const char *cur;    /* "cur"    — the node being visited */
    const char *out;    /* "out"    — the reversed result (postorder only) */
    const char *idx;    /* "idx"    — the reversal cursor (postorder only) */
    const char *append; /* "append" */
    const char *len;    /* "len" */
    const char *list;   /* "List" (the CapWords annotation, naming R2) */
    const char *intty;  /* "int" */
    /* GRAPH orders only — the cycle-safety machinery. */
    const char *state; /* "state" — ENTER/EXIT frame tags, parallel to stack */
    const char *seen;  /* "seen"  — the visited set, keyed by identity */
    const char *st;    /* "st"    — the popped frame's tag */
    const char *idfn;  /* the hidden identity builtin (`id`, unrefused at
                          compile time: VELO_LANG_NATIVE_IDENTITY) */
    const char *add;   /* "add"   — set insertion */
    const char *setty; /* "set" */
    /* BFS only. A queue only GROWS — `head` walks forward through it — so the
     * stack's slot-reuse dance is not needed and there is no `sp`. */
    const char *queue; /* "queue" */
    const char *head;  /* "head" */
    /* Sum edges only: the variant pattern's binding of a pushed child. */
    const char *child; /* "child" */
    /* The CONTAINER and its CURSOR, resolved once per walk so the shared body
     * does not branch on the shape at every mention: stack/sp depth-first,
     * queue/head breadth-first. ("queue" and "stack" are both 5 characters,
     * which is a coincidence, not something to rely on.) */
    const char *cont;
    uint32_t cont_len;
    const char *cursor;
    uint32_t cursor_len;
    bool bfs;
} iter_lex_t;

/* Is @p ann the struct's OWN type, as WRITTEN? Detection is on the annotation
 * rather than the resolved type because it must work identically for a generic
 * struct, whose self-edge is spelled `Name[T, …]` and whose field types are not
 * resolvable until monomorphization. A module-qualified `mod.Name` is never an
 * own-edge (`a` is the qualifier), and type ARGUMENTS are not compared: any
 * spelling other than the struct's own parameters fails the synthesized body's
 * own type check, which is the honest place to report it. `Name | None` is
 * `Name`. */
static bool
iter_ann_is_own(const velo_ast_node_t *ann, const velo_ast_node_t *sdecl)
{
    ann = tc_ann_strip_optional(ann);
    return ann != NULL && ann->kind == VELO_AST_TYPE && ann->a == NULL &&
           ann->text_len == sdecl->text_len &&
           memcmp(ann->text, sdecl->text, ann->text_len) == 0;
}

/* `List[<own>]`. */
static bool
iter_ann_is_own_list(const velo_ast_node_t *ann, const velo_ast_node_t *sdecl)
{
    ann = tc_ann_strip_optional(ann);
    return ann != NULL && ann->kind == VELO_AST_TYPE && ann->a == NULL &&
           ann->text_len == 4 && memcmp(ann->text, "List", 4) == 0 &&
           ann->items.count == 1 && iter_ann_is_own(ann->items.items[0], sdecl);
}

/* The sum declaration @p ann names (bare, `| None` stripped) when it holds
 * @p sdecl as a variant, else NULL. A variant is told by its stamped decl,
 * or by its bare name before the variant pass has stamped it. */
static const velo_ast_node_t *
iter_ann_sum_holding(const tc_t *tc, const velo_ast_node_t *ann,
                     const velo_ast_node_t *sdecl)
{
    ann = tc_ann_strip_optional(ann);
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->a != NULL ||
        ann->items.count != 0) {
        return NULL;
    }
    /* By the struct's own module: the synthesis runs outside any module's
     * scope, and the sum sits beside the struct (it names it). */
    const velo_ast_node_t *sum =
        module_member_sum(tc, sdecl->mod_id, ann->text, ann->text_len);
    if (sum == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < sum->items.count; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        if (v->named_decl != NULL
                ? v->named_decl == sdecl
                : v->a == NULL && v->text_len == sdecl->text_len &&
                      memcmp(v->text, sdecl->text, v->text_len) == 0) {
            return sum;
        }
    }
    return NULL;
}

/* `List[<a sum holding the struct>]`. */
static bool
iter_ann_is_sum_list(const tc_t *tc, const velo_ast_node_t *ann,
                     const velo_ast_node_t *sdecl)
{
    ann = tc_ann_strip_optional(ann);
    return ann != NULL && ann->kind == VELO_AST_TYPE && ann->a == NULL &&
           ann->text_len == 4 && memcmp(ann->text, "List", 4) == 0 &&
           ann->items.count == 1 &&
           iter_ann_sum_holding(tc, ann->items.items[0], sdecl) != NULL;
}

/* Is field annotation @p ann an EDGE of @p sdecl: its own type, a sum holding
 * it, or a List of either? */
static bool
iter_ann_is_edge(const tc_t *tc, const velo_ast_node_t *ann,
                 const velo_ast_node_t *sdecl)
{
    return iter_ann_is_own(ann, sdecl) || iter_ann_is_own_list(ann, sdecl) ||
           iter_ann_sum_holding(tc, ann, sdecl) != NULL ||
           iter_ann_is_sum_list(tc, ann, sdecl);
}

/* The @p k-th traversal edge of @p sdecl, or NULL when there is no k-th one.
 *
 * WHICH fields are edges, and in what ORDER, is the one question `@edges`
 * answers: with it, exactly the fields it names, in the order it names them;
 * without it, every edge-typed field in declaration order. That default is
 * convenient and, for a `parent` back-pointer, WRONG — it walks upward, so
 * iterating a subtree quietly iterates the whole tree — which is why naming
 * them is available and why the docs say so.
 *
 * Resolving on demand rather than building an array keeps this allocation-free
 * and keeps the two sources behind one accessor, so the push loop never learns
 * which one it is reading.
 */
static const velo_ast_node_t *
iter_edge_at(const tc_t *tc, const velo_ast_node_t *sdecl,
             const velo_ast_node_t *edges, size_t k)
{
    if (edges != NULL) {
        if (k >= edges->items.count) {
            return NULL;
        }
        const velo_ast_node_t *name = edges->items.items[k];
        for (size_t i = 0; i < sdecl->items.count; i++) {
            const velo_ast_node_t *f = sdecl->items.items[i];
            if (f->text_len == name->text_len &&
                memcmp(f->text, name->text, name->text_len) == 0) {
                return f;
            }
        }
        /* Unresolved. Reachable ONLY from iter_edges_ok, which is what turns
         * it into "it has no field 'x'"; the count and push loops both run
         * after that validation, so it never fires there. Leaving it
         * unreported would not crash — it would silently truncate the walk at
         * the bad name, which is worse. */
        return NULL;
    }
    size_t seen = 0;
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (iter_ann_is_edge(tc, f->a, sdecl)) {
            if (seen == k) {
                return f;
            }
            seen++;
        }
    }
    return NULL;
}

/* Validate an `@edges` list against @p sdecl: every name must resolve to a
 * field, that field must actually be an edge (iter_ann_is_edge), and no field
 * may be named twice. Reports and returns false on the first problem. */
bool
iter_edges_ok(tc_t *tc, const velo_ast_node_t *sdecl,
              const velo_ast_node_t *edges)
{
    for (size_t k = 0; k < edges->items.count; k++) {
        const velo_ast_node_t *name = edges->items.items[k];
        if (name->kind != VELO_AST_IDENT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                    "'@edges' on '%.*s': names a struct's own fields, as bare "
                    "names — '@edges[left, right]'",
                    (int)sdecl->text_len, sdecl->text);
            return false;
        }
        for (size_t j = 0; j < k; j++) {
            const velo_ast_node_t *prev = edges->items.items[j];
            if (prev->text_len == name->text_len &&
                memcmp(prev->text, name->text, name->text_len) == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                        "'@edges' on '%.*s': '%.*s' is named twice",
                        (int)sdecl->text_len, sdecl->text, (int)name->text_len,
                        name->text);
                return false;
            }
        }
        const velo_ast_node_t *f = iter_edge_at(tc, sdecl, edges, k);
        if (f == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                    "'@edges' on '%.*s': it has no field '%.*s'",
                    (int)sdecl->text_len, sdecl->text, (int)name->text_len,
                    name->text);
            return false;
        }
        if (!iter_ann_is_edge(tc, f->a, sdecl)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                    "'@edges' on '%.*s': field '%.*s' is not a '%.*s', a sum "
                    "holding it, or a List of either, so it cannot be an edge",
                    (int)sdecl->text_len, sdecl->text, (int)name->text_len,
                    name->text, (int)sdecl->text_len, sdecl->text);
            return false;
        }
    }
    return true;
}

/* The stack PUSH for one edge, taking ownership of the @p child expression:
 *
 *     if <child> != None:
 *         if sp < len(stack):
 *             stack[sp] = <child>
 *         else:
 *             stack.append(<child>)
 *         sp = sp + 1
 *
 * A velo list cannot SHRINK (there is no `pop`), so the stack only ever grows
 * and `sp` — not `len(stack)` — is the live depth. A push therefore either
 * reuses a slot some earlier pop freed or extends by one; that two-armed `if`
 * is the whole reason the traversal can be iterative without a list that
 * shrinks. The None guard is not optional: every struct reference is nullable,
 * so an absent child is None and dereferencing it would fault.
 */
static velo_ast_node_t *
derive_iter_push_raw(tc_t *tc, const velo_ast_node_t *at, const iter_lex_t *lx,
                     velo_ast_node_t *child, int state_val)
{
    if (lx->bfs) {
        /* A queue only GROWS and its cursor is the READ position, so a push is
         * just an append: no slot to reuse, no cursor to move, and no ENTER/
         * EXIT frames (reverse level order gives BFS its postorder instead).
         * There is therefore no state list to tag — asserted rather than left
         * for a reader to infer from the two distant call sites. */
        assert(state_val < 0 &&
               "breadth-first has no ENTER/EXIT frames to tag");
        velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
        if (!derive_stmt(
                body, derive_expr_stmt(
                          at, derive_method_call(
                                  at, derive_ident(at, lx->cont, lx->cont_len),
                                  lx->append, 6, child, false)))) {
            velo_ast_free(body);
            return NULL;
        }
        return body;
    }
    velo_ast_node_t *slotted = velo_ast_clone(child);
    if (slotted == NULL) {
        velo_ast_free(child);
        return NULL;
    }
    /* stack[sp] = <child>   [; state[sp] = <state_val>] */
    velo_ast_node_t *reuse = derive_node(VELO_AST_BLOCK, at);
    bool ok = derive_stmt(
        reuse, derive_assign(at,
                             derive_index(at, derive_ident(at, lx->stack, 5),
                                          derive_ident(at, lx->sp, 2)),
                             slotted));
    if (ok && state_val >= 0) {
        ok = derive_stmt(
            reuse,
            derive_assign(at,
                          derive_index(at, derive_ident(at, lx->state, 5),
                                       derive_ident(at, lx->sp, 2)),
                          derive_int(tc, at, state_val)));
    }
    if (!ok) {
        velo_ast_free(reuse);
        velo_ast_free(child);
        return NULL;
    }
    /* stack.append(<child>)   [; state.append(<state_val>)] */
    velo_ast_node_t *grow = derive_node(VELO_AST_BLOCK, at);
    ok = derive_stmt(
        grow, derive_expr_stmt(
                  at, derive_method_call(at, derive_ident(at, lx->stack, 5),
                                         lx->append, 6, child, false)));
    if (ok && state_val >= 0) {
        ok = derive_stmt(
            grow, derive_expr_stmt(
                      at, derive_method_call(
                              at, derive_ident(at, lx->state, 5), lx->append, 6,
                              derive_int(tc, at, state_val), false)));
    }
    if (!ok) {
        velo_ast_free(grow);
        velo_ast_free(reuse);
        return NULL;
    }
    /* if sp < len(stack): <reuse> else: <grow> ; then sp = sp + 1 */
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
    ok = derive_stmt(
        body, derive_if(at,
                        derive_bin(at, VELO_TOK_LT, derive_ident(at, lx->sp, 2),
                                   derive_builtin_call(
                                       at, lx->len, 3,
                                       derive_ident(at, lx->stack, 5))),
                        reuse, grow, true));
    if (!ok) {
        velo_ast_free(body); /* derive_if consumed (and freed) both arms */
        return NULL;
    }
    ok = derive_stmt(body, derive_assign(at, derive_ident(at, lx->sp, 2),
                                         derive_bin(at, VELO_TOK_PLUS,
                                                    derive_ident(at, lx->sp, 2),
                                                    derive_int(tc, at, 1))));
    if (!ok) {
        velo_ast_free(body);
        return NULL;
    }
    return body;
}

/* The same push, guarded by `if <child> != None:` — every struct reference is
 * nullable, so an absent edge is None and pushing it would fault on the next
 * pop. Takes ownership of @p child. */
static velo_ast_node_t *
derive_iter_push(tc_t *tc, const velo_ast_node_t *at, const iter_lex_t *lx,
                 velo_ast_node_t *child, int state_val)
{
    velo_ast_node_t *guard = velo_ast_clone(child);
    if (guard == NULL) {
        velo_ast_free(child);
        return NULL;
    }
    velo_ast_node_t *body = derive_iter_push_raw(tc, at, lx, child, state_val);
    if (body == NULL) {
        velo_ast_free(guard);
        return NULL;
    }
    return derive_if(
        at, derive_bin(at, VELO_TOK_NE, guard, derive_node(VELO_AST_NONE, at)),
        body, NULL, false);
}

/* The push of a SUM-typed edge value @p child (taking ownership), which walks
 * only the items that ARE the struct:
 *
 *     match <child>:
 *         case S as child:
 *             <push child>
 *
 * The variant pattern binds the object itself, so a graph walk's `id` keys
 * the node in the tree; None and every other variant match no arm. */
static velo_ast_node_t *
derive_iter_push_variant(tc_t *tc, const velo_ast_node_t *sdecl,
                         const iter_lex_t *lx, velo_ast_node_t *child,
                         int state_val)
{
    velo_ast_node_t *ty =
        derive_named(VELO_AST_TYPE, sdecl, sdecl->text, sdecl->text_len);
    velo_ast_node_t *pat = derive_named(VELO_AST_PATTERN, sdecl, lx->child, 5);
    velo_ast_node_t *arm = derive_node(VELO_AST_MATCH_CASE, sdecl);
    velo_ast_node_t *mat = derive_node(VELO_AST_MATCH, sdecl);
    velo_ast_node_t *body = derive_iter_push_raw(
        tc, sdecl, lx, derive_ident(sdecl, lx->child, 5), state_val);
    if (child == NULL || ty == NULL || pat == NULL || arm == NULL ||
        mat == NULL || body == NULL) {
        velo_ast_free(ty);
        velo_ast_free(pat);
        velo_ast_free(arm);
        velo_ast_free(mat);
        velo_ast_free(body);
        velo_ast_free(child);
        return NULL;
    }
    pat->aux = VELO_AST_PAT_REFINE; /* `S as child`: the checker's to judge */
    pat->a = ty;
    arm->a = pat;
    arm->c = body;
    mat->a = child;
    if (!derive_stmt(mat, arm)) {
        velo_ast_free(mat);
        return NULL;
    }
    return mat;
}

/* Build and inject an `__iter__` for @p sdecl — the traversal `@derive[iter]`
 * asks for:
 *
 *     def __iter__(self) -> List[S]:
 *         mut acc: List[S] = []
 *         mut stack: List[S] = []
 *         stack.append(self)
 *         mut sp: int = 1
 *         while sp > 0:
 *             sp = sp - 1
 *             cur: S = stack[sp]
 *             acc.append(cur)
 *             <push each edge child>
 *         return acc
 *
 * ITERATIVE, with an explicit stack, deliberately: a recursive walk would spend
 * a VM frame per level and a deep tree would exhaust the call stack, and the
 * depth of a user's object graph is not the compiler's to bound.
 *
 * An EDGE is a field of the struct's own type `S` (a nullable reference — None
 * terminates), of a sum holding `S` (only its `S` items are pushed:
 * derive_iter_push_variant), or a List of either. WHICH fields, and in what
 * order, is `@edges`'s answer when it is present and inference's otherwise —
 * see iter_edge_at. Edges are UNROLLED here, one push block each, because the
 * list is known at synthesis time. Push order is REVERSED for preorder so that
 * a LIFO stack pops the edges in EDGE order.
 *
 * POSTORDER is the same walk with the edges pushed FORWARD, accumulated into
 * `acc` and then reversed into `out` — the two-stack postorder, with `acc`
 * standing in for the second stack:
 *
 *         mut out: List[S] = []
 *         mut idx: int = len(acc) - 1
 *         while idx >= 0:
 *             out.append(acc[idx])
 *             idx = idx - 1
 *         return out
 *
 * THREE ORTHOGONAL AXES, each with a default, so one body emits eight shapes:
 *
 *   which nodes  graph (default) keeps a `seen: Set[int]` keyed by `id()`, so a
 *                shared node is visited once and a CYCLE TERMINATES; `tree`
 *                drops the set — faster, and does not terminate on a cycle.
 *   direction    dfs (default) walks the stack above; `bfs` swaps it for a
 *                QUEUE — `cont`/`cursor` are resolved once per walk, so the
 *                body below reads the same for both. A queue only GROWS and
 *                its cursor is the READ position, so a bfs push is a plain
 *                append: no slot reuse, no ENTER/EXIT frames.
 *   order        preorder (default) emits on the way in; `postorder` emits
 *                after everything below. Depth-first over a GRAPH does that
 *                with EXIT frames (a true DFS finish order, not a reversed
 *                preorder); every other shape reverses `acc` at the end —
 *                which for bfs is the reverse level order.
 *
 * All eight lower natively on both backends. Only the CONTAINER differs in
 * cost: the stack reuses popped slots and stays O(depth), while the queue
 * retains every enqueue and is O(edges) — a velo list cannot shrink.
 */
velo_error_code_t
synthesize_iter_method(tc_t *tc, velo_ast_node_t *sdecl, bool postorder,
                       bool graph, bool bfs)
{
    const velo_ast_node_t *existing = method_lookup(sdecl, "__iter__", 8);
    if (existing != NULL) {
        /* A previous check's own injection — succeed idempotently (see the
         * __str__ guard). */
        if (existing->derived) {
            return VELO_SUCCESS;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[iter]' on '%.*s': it already declares __iter__ — "
                "remove one",
                (int)sdecl->text_len, sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    /* A GENERIC struct is refused, for a reason that is not this pass's to fix:
     * the traversal has to hold `List[Self]`, and a self-referential generic
     * nested inside a container annotation does not currently resolve to the
     * MONOMORPHIZED clone — `List[Cell[T]]` in a `Cell[T]` method becomes a
     * list of `Cell[int]` while `self` is the clone `Cell___G___int`, and the
     * append is rejected. That is a pre-existing front-end gap (a hand-written
     * `def chain(self) -> List[Cell[T]]` fails identically, with no `@derive`
     * anywhere), so `@derive[str]` / `@derive[eq]` — whose bodies never build a
     * container of Self — are generic-clean while this one cannot be. Refuse it
     * HERE, naming the limitation, rather than synthesizing a body whose type
     * error points at the struct declaration and reads like a compiler bug. */
    if (velo_ast_decl_is_generic(sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[iter]' on '%.*s': a generic struct cannot derive a "
                "traversal yet — its 'List[%.*s[…]]' accumulator does not "
                "resolve to the monomorphized struct",
                (int)sdecl->text_len, sdecl->text, (int)sdecl->text_len,
                sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }
    /* `@edges[a, b]` names the edges outright; without it every self-typed
     * field is inferred to be one. Already VALIDATED by the caller, for every
     * struct carrying the decorator — so every name here resolves, which is
     * what lets the count and push loops treat iter_edge_at's NULL as "no k-th
     * edge" and nothing else. */
    const velo_ast_node_t *edge_sel = velo_lang_meta_edges(sdecl);
    /* An edge is a self-typed field; a struct with none traverses only itself,
     * which is never what `@derive[iter]` was written for — say so rather than
     * synthesizing a one-element walk. */
    size_t nedges = 0;
    while (iter_edge_at(tc, sdecl, edge_sel, nedges) != NULL) {
        nedges++;
    }
    if (nedges == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sdecl,
                "'@derive[iter]' on '%.*s': it has no field of its own type — "
                "there is nothing to traverse (an edge is a '%.*s', a sum "
                "holding it, or a List of either)",
                (int)sdecl->text_len, sdecl->text, (int)sdecl->text_len,
                sdecl->text);
        return VELO_ERROR_LANG_TYPE;
    }

    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    iter_lex_t lx = {
        .self = velo_ast_own_text(prog, "self", 4),
        .acc = velo_ast_own_text(prog, "acc", 3),
        .stack = velo_ast_own_text(prog, "stack", 5),
        .sp = velo_ast_own_text(prog, "sp", 2),
        .cur = velo_ast_own_text(prog, "cur", 3),
        .out = velo_ast_own_text(prog, "out", 3),
        .idx = velo_ast_own_text(prog, "idx", 3),
        .append = velo_ast_own_text(prog, "append", 6),
        .len = velo_ast_own_text(prog, "len", 3),
        .list = velo_ast_own_text(prog, "List", 4),
        .intty = velo_ast_own_text(prog, "int", 3),
        .state = velo_ast_own_text(prog, "state", 5),
        .seen = velo_ast_own_text(prog, "seen", 4),
        .st = velo_ast_own_text(prog, "st", 2),
        .idfn = velo_ast_own_text(prog, VELO_LANG_NATIVE_IDENTITY,
                                  sizeof VELO_LANG_NATIVE_IDENTITY - 1),
        .add = velo_ast_own_text(prog, "add", 3),
        .setty = velo_ast_own_text(prog, "Set", 3),
        .queue = velo_ast_own_text(prog, "queue", 5),
        .head = velo_ast_own_text(prog, "head", 4),
        .child = velo_ast_own_text(prog, "child", 5),
        .bfs = bfs,
    };
    /* Each length sits beside the literal it measures, so renaming one of the
     * names cannot silently keep the other's length. (They happen to match
     * today; that is a coincidence, not an invariant.) */
    if (bfs) {
        lx.cont = lx.queue; /* "queue" */
        lx.cont_len = 5u;
        lx.cursor = lx.head; /* "head" */
        lx.cursor_len = 4u;
    } else {
        lx.cont = lx.stack; /* "stack" */
        lx.cont_len = 5u;
        lx.cursor = lx.sp; /* "sp" */
        lx.cursor_len = 2u;
    }
    const char *name_lex = velo_ast_own_text(prog, "__iter__", 8);
    static const char doc[] = "\"\"\"Traversal derived by @derive[iter].\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    if (lx.self == NULL || lx.acc == NULL || lx.stack == NULL ||
        lx.sp == NULL || lx.cur == NULL || lx.out == NULL || lx.idx == NULL ||
        lx.append == NULL || lx.len == NULL || lx.list == NULL ||
        lx.intty == NULL || lx.state == NULL || lx.seen == NULL ||
        lx.st == NULL || lx.idfn == NULL || lx.add == NULL ||
        lx.setty == NULL || lx.queue == NULL || lx.head == NULL ||
        lx.child == NULL || name_lex == NULL || doc_lex == NULL) {
        goto oom;
    }

    /* The `while` body: pop, visit, then push each edge. */
    velo_ast_node_t *loop = derive_node(VELO_AST_BLOCK, sdecl);
    bool ok = loop != NULL;
    if (!bfs) {
        /* sp = sp - 1 — a stack's cursor is a DEPTH, so it moves before the
         * read. */
        ok = ok &&
             derive_stmt(
                 loop,
                 derive_assign(
                     sdecl, derive_ident(sdecl, lx.cursor, lx.cursor_len),
                     derive_bin(sdecl, VELO_TOK_MINUS,
                                derive_ident(sdecl, lx.cursor, lx.cursor_len),
                                derive_int(tc, sdecl, 1))));
    }
    /* cur: S = <cont>[<cursor>] */
    ok = ok &&
         derive_stmt(
             loop,
             derive_let(
                 sdecl, lx.cur, 3, derive_struct_type(sdecl, sdecl),
                 derive_index(sdecl, derive_ident(sdecl, lx.cont, lx.cont_len),
                              derive_ident(sdecl, lx.cursor, lx.cursor_len)),
                 false));
    if (bfs) {
        /* head = head + 1 — a queue's cursor is a READ POSITION, so it moves
         * after the read. */
        ok = ok &&
             derive_stmt(
                 loop,
                 derive_assign(
                     sdecl, derive_ident(sdecl, lx.cursor, lx.cursor_len),
                     derive_bin(sdecl, VELO_TOK_PLUS,
                                derive_ident(sdecl, lx.cursor, lx.cursor_len),
                                derive_int(tc, sdecl, 1))));
    }
    /* st: int = state[sp] — the popped frame's ENTER/EXIT tag (graph postorder
     * only, where a node is pushed twice: once to descend, once to emit). */
    if (graph && postorder && !bfs) {
        ok =
            ok &&
            derive_stmt(
                loop,
                derive_let(sdecl, lx.st, 2,
                           derive_named(VELO_AST_TYPE, sdecl, lx.intty, 3),
                           derive_index(sdecl, derive_ident(sdecl, lx.state, 5),
                                        derive_ident(sdecl, lx.sp, 2)),
                           false));
    }

    /* Where the edge pushes land. A TREE walk visits on the spot and pushes
     * straight into the loop body. A GRAPH walk does all of it — the visit and
     * the descent — only for a node it has not seen, so both go into a block
     * that gets wrapped in the `seen` guard once the edges are in it.
     *
     * Building the guarded block FIRST and wrapping it LAST is deliberate:
     * `guarded` stays owned here until exactly one `derive_if` consumes it, so
     * there is never a pointer into a block the tree already owns. */
    velo_ast_node_t *guarded = NULL;
    velo_ast_node_t *edges = loop;
    if (graph) {
        guarded = derive_node(VELO_AST_BLOCK, sdecl);
        ok = ok && guarded != NULL;
        /* seen.add(id(cur)) — claim the node before descending, so a cycle
         * back to it terminates instead of pushing it forever. */
        ok = ok && derive_stmt(
                       guarded,
                       derive_expr_stmt(
                           sdecl, derive_method_call(
                                      sdecl, derive_ident(sdecl, lx.seen, 4),
                                      lx.add, 3,
                                      derive_builtin_call(
                                          sdecl, lx.idfn,
                                          sizeof VELO_LANG_NATIVE_IDENTITY - 1,
                                          derive_ident(sdecl, lx.cur, 3)),
                                      false)));
        if (postorder && !bfs) {
            /* Re-push cur as its EXIT frame, BEFORE the children, so it pops
             * after every one of them — that is what makes this a true DFS
             * postorder over a graph rather than a reversed preorder. (BFS has
             * no such frame: its postorder is the reversed level order, which
             * already puts every node after everything below it.) */
            ok = ok &&
                 derive_stmt(guarded, derive_iter_push_raw(
                                          tc, sdecl, &lx,
                                          derive_ident(sdecl, lx.cur, 3), 1));
        } else {
            ok = ok &&
                 derive_stmt(
                     guarded,
                     derive_expr_stmt(
                         sdecl,
                         derive_method_call(
                             sdecl, derive_ident(sdecl, lx.acc, 3), lx.append,
                             6, derive_ident(sdecl, lx.cur, 3), false)));
        }
        edges = ok ? guarded : NULL;
    } else {
        /* acc.append(cur) */
        ok = ok &&
             derive_stmt(
                 loop, derive_expr_stmt(
                           sdecl,
                           derive_method_call(
                               sdecl, derive_ident(sdecl, lx.acc, 3), lx.append,
                               6, derive_ident(sdecl, lx.cur, 3), false)));
    }
    if (!ok) {
        velo_ast_free(guarded);
        velo_ast_free(loop);
        goto oom;
    }

    /* One push block per edge. Edges are pushed in REVERSE so the LIFO stack
     * pops them in EDGE order — the `@edges` list when there is one, field
     * declaration order when they are inferred — except a TREE postorder,
     * which pushes them forward because its final reversal flips the whole
     * visit order back. A graph postorder does NOT reverse at the end (its EXIT
     * frames already order it), so it pushes in reverse like the rest. */
    bool fwd_edges = bfs || (postorder && !graph);
    /* A graph postorder tags each child frame ENTER (0); every other shape
     * carries no state list at all. */
    int child_state = (graph && postorder && !bfs) ? 0 : -1;
    size_t listvar = 0;
    for (size_t k = 0; k < nedges && ok; k++) {
        /* The k-th EDGE, not the k-th field: `@edges` may name a subset, in its
         * own order, so the walk order is the edge list's — never the struct's
         * field order. */
        const velo_ast_node_t *f =
            iter_edge_at(tc, sdecl, edge_sel, fwd_edges ? k : nedges - 1 - k);
        const velo_ast_node_t *ann = f->a;
        /* A SUM edge pushes only the items that are the struct. */
        bool sum_edge = iter_ann_sum_holding(tc, ann, sdecl) != NULL ||
                        iter_ann_is_sum_list(tc, ann, sdecl);
        if (iter_ann_is_own(ann, sdecl) ||
            iter_ann_sum_holding(tc, ann, sdecl) != NULL) {
            velo_ast_node_t *child = derive_field_access(sdecl, lx.cur, 3, f);
            ok = derive_stmt(
                edges, sum_edge ? derive_iter_push_variant(tc, sdecl, &lx,
                                                           child, child_state)
                                : derive_iter_push(tc, sdecl, &lx, child,
                                                   child_state));
            continue;
        }
        /* A `List[S]` edge is walked with its own cursor. Preorder steps it
         * DOWN so the pushes land reversed like the scalar edges above;
         * postorder steps it up. Each list edge gets its own loop variable —
         * the only synthesized name that has to be unique. */
        char nbuf[24];
        int nlen = snprintf(nbuf, sizeof nbuf, "i%zu", listvar++);
        const char *ivar =
            nlen > 0 ? velo_ast_own_text(prog, nbuf, (size_t)nlen) : NULL;
        if (ivar == NULL) {
            ok = false;
            break;
        }
        uint32_t ilen = (uint32_t)nlen;
        velo_ast_node_t *inner = derive_node(VELO_AST_BLOCK, sdecl);
        bool iok = inner != NULL;
        if (iok) {
            velo_ast_node_t *elem =
                derive_index(sdecl, derive_field_access(sdecl, lx.cur, 3, f),
                             derive_ident(sdecl, ivar, ilen));
            iok = derive_stmt(
                inner,
                sum_edge ? derive_iter_push_variant(tc, sdecl, &lx, elem,
                                                    child_state)
                         : derive_iter_push(tc, sdecl, &lx, elem, child_state));
        }
        iok = iok &&
              derive_stmt(inner, derive_assign(
                                     sdecl, derive_ident(sdecl, ivar, ilen),
                                     derive_bin(sdecl,
                                                fwd_edges ? VELO_TOK_PLUS
                                                          : VELO_TOK_MINUS,
                                                derive_ident(sdecl, ivar, ilen),
                                                derive_int(tc, sdecl, 1))));
        if (!iok) {
            velo_ast_free(inner);
            ok = false;
            break;
        }
        /* mut iN: int = <fwd_edges ? 0 : len(cur.f) - 1> */
        velo_ast_node_t *init =
            fwd_edges
                ? derive_int(tc, sdecl, 0)
                : derive_bin(sdecl, VELO_TOK_MINUS,
                             derive_builtin_call(
                                 sdecl, lx.len, 3,
                                 derive_field_access(sdecl, lx.cur, 3, f)),
                             derive_int(tc, sdecl, 1));
        ok = derive_stmt(
            edges, derive_let(sdecl, ivar, ilen,
                              derive_named(VELO_AST_TYPE, sdecl, lx.intty, 3),
                              init, true));
        /* while <fwd_edges ? iN < len(cur.f) : iN >= 0>: <inner> */
        velo_ast_node_t *cond =
            fwd_edges
                ? derive_bin(sdecl, VELO_TOK_LT,
                             derive_ident(sdecl, ivar, ilen),
                             derive_builtin_call(
                                 sdecl, lx.len, 3,
                                 derive_field_access(sdecl, lx.cur, 3, f)))
                : derive_bin(sdecl, VELO_TOK_GE,
                             derive_ident(sdecl, ivar, ilen),
                             derive_int(tc, sdecl, 0));
        if (!ok) {
            velo_ast_free(cond);
            velo_ast_free(inner);
            break;
        }
        ok = derive_stmt(edges, derive_while(sdecl, cond, inner));
    }

    /* Now the edges are in it, wrap the guarded block and attach it — the one
     * point where `guarded` is consumed. */
    if (ok && graph) {
        /* if not (id(cur) in seen): <guarded> */
        velo_ast_node_t *seen_if = derive_if(
            sdecl,
            derive_unary(sdecl, VELO_TOK_KW_NOT,
                         derive_bin(sdecl, VELO_TOK_KW_IN,
                                    derive_builtin_call(
                                        sdecl, lx.idfn,
                                        sizeof VELO_LANG_NATIVE_IDENTITY - 1,
                                        derive_ident(sdecl, lx.cur, 3)),
                                    derive_ident(sdecl, lx.seen, 4))),
            guarded, NULL, false);
        guarded = NULL; /* consumed either way */
        if (!postorder || bfs) {
            ok = derive_stmt(loop, seen_if);
        } else {
            /* if st == 1: acc.append(cur) else: <seen_if> */
            velo_ast_node_t *emit = derive_node(VELO_AST_BLOCK, sdecl);
            velo_ast_node_t *descend = derive_node(VELO_AST_BLOCK, sdecl);
            /* Both derive_stmt calls MUST run. `&&` would short-circuit the
             * second when the first fails, and then nothing consumes or frees
             * `seen_if` — which by now owns `guarded`, i.e. every edge push
             * built above. Sequencing them (and folding the earlier result in
             * afterwards) keeps `seen_if` consumed on exactly one path. */
            bool dok = derive_stmt(
                emit,
                derive_expr_stmt(
                    sdecl, derive_method_call(
                               sdecl, derive_ident(sdecl, lx.acc, 3), lx.append,
                               6, derive_ident(sdecl, lx.cur, 3), false)));
            dok = derive_stmt(descend, seen_if) && dok;
            seen_if = NULL; /* derive_stmt consumed it (or freed it) */
            if (!dok) {
                velo_ast_free(emit);
                velo_ast_free(descend);
                ok = false;
            } else {
                ok = derive_stmt(
                    loop, derive_if(sdecl,
                                    derive_bin(sdecl, VELO_TOK_EQ,
                                               derive_ident(sdecl, lx.st, 2),
                                               derive_int(tc, sdecl, 1)),
                                    emit, descend, true));
            }
        }
    }
    if (!ok) {
        velo_ast_free(guarded);
        velo_ast_free(loop);
        goto oom;
    }

    /* The method body around that loop. */
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, sdecl);
    if (body == NULL) {
        velo_ast_free(loop);
        goto oom;
    }
    /* mut acc: List[S] = [] ; mut stack: List[S] = [] */
    ok = derive_stmt(
        body, derive_let(sdecl, lx.acc, 3,
                         derive_list_type(sdecl, lx.list,
                                          derive_struct_type(sdecl, sdecl)),
                         derive_empty_list(sdecl), true));
    ok = ok && derive_stmt(body, derive_let(sdecl, lx.cont, lx.cont_len,
                                            derive_list_type(sdecl, lx.list,
                                                             derive_struct_type(
                                                                 sdecl, sdecl)),
                                            derive_empty_list(sdecl), true));
    if (graph) {
        /* mut seen: Set[int] = {0}
         *
         * Seeded rather than empty, and NOT with the root's identity: this walk
         * claims a node when it POPS it, so seeding with the root would skip
         * the root itself. 0 is the identity None yields (nat_id and the C
         * backend agree on that), and None is never pushed — so 0 can never
         * collide with a live node, and the literal is non-empty. It has to be
         * non-empty: `{}` parses as an empty DICT, and `set()` is not lowered
         * natively by the C backend, so either would cost the whole program
         * its native compilation. */
        /* Each element is built into a temp and NULL-checked BEFORE the append:
         * ast_items_append does not check its node, so appending a failed
         * builder's NULL would succeed and plant a NULL child that a later walk
         * dereferences. Every other builder here guards the same way. */
        velo_ast_node_t *seed = derive_node(VELO_AST_SET, sdecl);
        velo_ast_node_t *zero = ok ? derive_int(tc, sdecl, 0) : NULL;
        ok = ok && seed != NULL && zero != NULL &&
             ast_items_append(&seed->items, zero);
        if (!ok) {
            velo_ast_free(zero);
        }
        velo_ast_node_t *setty =
            ok ? derive_named(VELO_AST_TYPE, sdecl, lx.setty, 3) : NULL;
        velo_ast_node_t *elem =
            ok ? derive_named(VELO_AST_TYPE, sdecl, lx.intty, 3) : NULL;
        ok = ok && setty != NULL && elem != NULL &&
             ast_items_append(&setty->items, elem);
        if (!ok) {
            velo_ast_free(elem);
        }
        if (!ok) {
            velo_ast_free(seed);
            velo_ast_free(setty);
            velo_ast_free(loop);
            velo_ast_free(body);
            goto oom;
        }
        ok =
            derive_stmt(body, derive_let(sdecl, lx.seen, 4, setty, seed, true));
        if (postorder && !bfs) {
            /* mut state: List[int] = [] — the ENTER/EXIT tag per stack slot. */
            ok = ok &&
                 derive_stmt(body,
                             derive_let(sdecl, lx.state, 5,
                                        derive_list_type(
                                            sdecl, lx.list,
                                            derive_named(VELO_AST_TYPE, sdecl,
                                                         lx.intty, 3)),
                                        derive_empty_list(sdecl), true));
        }
    }
    /* stack.append(self) ; mut sp: int = 1 */
    ok = ok &&
         derive_stmt(
             body,
             derive_expr_stmt(
                 sdecl,
                 derive_method_call(
                     sdecl, derive_ident(sdecl, lx.cont, lx.cont_len),
                     lx.append, 6, derive_ident(sdecl, lx.self, 4), false)));
    if (graph && postorder && !bfs) {
        /* state.append(0) — the root enters like any other node. */
        ok = ok &&
             derive_stmt(body,
                         derive_expr_stmt(
                             sdecl, derive_method_call(
                                        sdecl, derive_ident(sdecl, lx.state, 5),
                                        lx.append, 6, derive_int(tc, sdecl, 0),
                                        false)));
    }
    /* mut <cursor>: int = <bfs ? 0 : 1> — a queue's cursor starts at the front;
     * a stack's is the DEPTH, which is 1 with the root already pushed. */
    ok = ok &&
         derive_stmt(body,
                     derive_let(sdecl, lx.cursor, lx.cursor_len,
                                derive_named(VELO_AST_TYPE, sdecl, lx.intty, 3),
                                derive_int(tc, sdecl, bfs ? 0 : 1), true));
    /* while <bfs ? head < len(queue) : sp > 0>: <loop> */
    if (!ok) {
        velo_ast_free(loop);
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *loop_cond =
        bfs ? derive_bin(sdecl, VELO_TOK_LT,
                         derive_ident(sdecl, lx.cursor, lx.cursor_len),
                         derive_builtin_call(
                             sdecl, lx.len, 3,
                             derive_ident(sdecl, lx.cont, lx.cont_len)))
            : derive_bin(sdecl, VELO_TOK_GT,
                         derive_ident(sdecl, lx.cursor, lx.cursor_len),
                         derive_int(tc, sdecl, 0));
    ok = derive_stmt(body, derive_while(sdecl, loop_cond, loop));
    /* Reverse at the end for every postorder EXCEPT the graph depth-first one,
     * which already emitted in true DFS finish order through its EXIT frames.
     * A tree DFS collected in reverse-visit order; a BFS collected level order,
     * whose reverse puts every node after everything below it. */
    if (postorder && !(graph && !bfs)) {
        /* mut out: List[S] = [] ; mut idx: int = len(acc) - 1 */
        ok = ok &&
             derive_stmt(body, derive_let(sdecl, lx.out, 3,
                                          derive_list_type(
                                              sdecl, lx.list,
                                              derive_struct_type(sdecl, sdecl)),
                                          derive_empty_list(sdecl), true));
        ok = ok &&
             derive_stmt(
                 body,
                 derive_let(sdecl, lx.idx, 3,
                            derive_named(VELO_AST_TYPE, sdecl, lx.intty, 3),
                            derive_bin(sdecl, VELO_TOK_MINUS,
                                       derive_builtin_call(
                                           sdecl, lx.len, 3,
                                           derive_ident(sdecl, lx.acc, 3)),
                                       derive_int(tc, sdecl, 1)),
                            true));
        /* while idx >= 0: out.append(acc[idx]) ; idx = idx - 1
         *
         * Built only once `ok` still holds, the way the field loop builds
         * `inner`. That is not tidiness: it keeps `rev`'s ownership
         * SINGLE-VALUED. `derive_while` and `derive_stmt` each consume `rev`
         * unconditionally — whichever one fails has already freed it — so an
         * `ok && derive_stmt(...)` here would be unable to tell "short-
         * circuited, rev untouched" from "ran and failed, rev already freed",
         * and freeing it after the fact would be a double free. */
        if (ok) {
            velo_ast_node_t *rev = derive_node(VELO_AST_BLOCK, sdecl);
            bool rok = rev != NULL;
            rok =
                rok &&
                derive_stmt(
                    rev,
                    derive_expr_stmt(
                        sdecl,
                        derive_method_call(
                            sdecl, derive_ident(sdecl, lx.out, 3), lx.append, 6,
                            derive_index(sdecl, derive_ident(sdecl, lx.acc, 3),
                                         derive_ident(sdecl, lx.idx, 3)),
                            false)));
            rok = rok && derive_stmt(
                             rev, derive_assign(
                                      sdecl, derive_ident(sdecl, lx.idx, 3),
                                      derive_bin(sdecl, VELO_TOK_MINUS,
                                                 derive_ident(sdecl, lx.idx, 3),
                                                 derive_int(tc, sdecl, 1))));
            if (!rok) {
                velo_ast_free(
                    rev); /* never consumed — the block is still ours */
                ok = false;
            } else {
                ok = derive_stmt(
                    body,
                    derive_while(sdecl,
                                 derive_bin(sdecl, VELO_TOK_GE,
                                            derive_ident(sdecl, lx.idx, 3),
                                            derive_int(tc, sdecl, 0)),
                                 rev));
            }
        }
    }
    /* return <acc | out> */
    ok = ok &&
         derive_stmt(
             body,
             derive_return(
                 sdecl,
                 derive_ident(sdecl,
                              (postorder && !(graph && !bfs)) ? lx.out : lx.acc,
                              3)));
    if (!ok) {
        velo_ast_free(body);
        goto oom;
    }

    /* def __iter__(self) -> List[S] */
    velo_ast_node_t *rettype =
        derive_list_type(sdecl, lx.list, derive_struct_type(sdecl, sdecl));
    velo_ast_node_t *self_param =
        derive_named(VELO_AST_PARAM, sdecl, lx.self, 4);
    if (rettype == NULL || self_param == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        goto oom;
    }
    self_param->aux = VELO_AST_PARAM_NORMAL;
    velo_ast_node_t *method =
        derive_named(VELO_AST_TASK_DECL, sdecl, name_lex, 8);
    if (method == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(self_param);
        goto oom;
    }
    method->a = rettype;
    method->b = body;
    method->doc = doc_lex;
    method->doc_len = (uint32_t)(sizeof(doc) - 1);
    if (!ast_items_append(&method->items, self_param)) {
        velo_ast_free(self_param);
        velo_ast_free(method); /* frees rettype (a) and body (b) */
        goto oom;
    }
    if (!derive_inject(sdecl, method)) {
        velo_ast_free(method);
        goto oom;
    }
    return VELO_SUCCESS;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sdecl, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}
