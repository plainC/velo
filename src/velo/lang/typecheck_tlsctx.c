/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_tlsctx.c
 * @brief `tls.TlsContext` OWNERSHIP (DEC-460-1 (b)): which task
 *        may free a context, and when a spawned child may BORROW one across
 *        cores.
 *
 * A `TlsContext` is an `@extern` handle: a raw `velo_tls_ctx_t *` the
 * placement walk cannot see into. The `SSL_CTX` behind it is immutable after
 * setup and safe to mint sessions from on any thread; what is NOT safe is the
 * FREE (`close_context`) racing a task on another core that still uses it
 * (measured before this file: a heap-use-after-free at `--cores 4`). The
 * ruling (DEC-460-1 (b)) is MOVE semantics: the context MOVES into the task
 * that will free it (the server loop), which frees it only after joining every
 * handler; the handlers BORROW it.
 *
 * TWO FACTS, both read off the fully checked tree (`resolved_decl`, `rtype`):
 *
 *   OWNING parameter -- a TlsContext parameter the task frees: passed to
 *   `close_context` (the `@extern` bound to `velo_tls_ctx_free`) or onward to
 *   another owning parameter (a lambda's body included). Passing a context to
 *   an owning parameter MOVES it (tc_check_tls_ctx_moves): a later read of
 *   that variable is a compile error.
 *
 *   BORROWING parameter -- a TlsContext parameter whose every use only READS
 *   the context: the first argument of `accept_tls` / `connect_tls`, an
 *   argument to another BORROWING parameter (positional or keyword), or a
 *   `== None` / `!= None` test. Never rebound, shadowed, captured by a lambda,
 *   passed to a method, stored or freed.
 *
 * The placement pass admits a TlsContext spawn argument (instead of pinning it
 * `arg-extern-handle`) when the child's parameter BORROWS and the spawner
 * provably keeps the context alive until the child is joined
 * (tc_tls_ctx_spawn_borrow_ok) -- see borrow_ok_at for the exact rule.
 *
 * Every walk here answers the CONSERVATIVE way when it cannot prove its fact:
 * not borrowing (the site pins), owning (the argument moves), a refusal.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/token.h" /* VELO_TOK_EQ / VELO_TOK_NE */
#include "velo/lang/type.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h" /* VELO_SUCCESS, VELO_ERROR_LANG_TYPE */

/* How deep the owning/borrowing/keep-alive walks follow a chain before
 * answering the conservative way. */
#define TLSCTX_MAX_DEPTH 32
/* The deepest AST path tracked when ordering a move against a use; the
 * deepest `with` nesting the keep-alive walk tracks (deeper: unknown block,
 * so the site is refused). */
#define TLSCTX_MAX_PATH 512
#define TLSCTX_MAX_WITHS 64

/* Is @p d an `@extern` (struct handle or function) whose `name=` is exactly
 * @p cname? The C NAME, not a velo spelling: an alias import or a renamed
 * binding still names the same C symbol. */
static bool
extern_cname_is(const velo_ast_node_t *d, const char *cname)
{
    velo_lang_meta_extern_t ext;
    if (d == NULL || !has_extern_attr(d) ||
        velo_lang_meta_extern(d, &ext, NULL) != VELO_SUCCESS ||
        ext.name == NULL) {
        return false;
    }
    const char *nm = ext.name;
    uint32_t nlen = ext.name_len;
    if (nlen >= 2 && nm[0] == '"' && nm[nlen - 1] == '"') {
        nm++;
        nlen -= 2;
    }
    size_t n = strlen(cname);
    return nlen == (uint32_t)n && memcmp(nm, cname, n) == 0;
}

bool
tc_rtype_is_tls_ctx(const velo_lang_type_t *t)
{
    return t != NULL && t->kind == VELO_LT_STRUCT &&
           extern_cname_is(t->sdecl, "velo_tls_ctx_t *");
}

/* A METHOD call (`o.m(...)`), as opposed to a module-qualified task call
 * (`tls.close_context(...)`). */
static bool
is_method_call(const velo_ast_node_t *call)
{
    return call->a != NULL && call->a->kind == VELO_AST_ATTR &&
           call->a->aux != VELO_AST_ATTR_MODULE_MEMBER;
}

/* The TASK_DECL a call reaches, or NULL (a function value, a builtin, or a
 * method on a receiver that is not a plain struct -- a protocol dispatches
 * to any implementor). A method call carries no resolved_decl
 * (docs/lang/resolved-ast.md), so its method is looked up on the receiver's
 * recorded struct type. */
static const velo_ast_node_t *
call_task(const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = call->resolved_decl;
    if (d == NULL && is_method_call(call) && call->a->a != NULL) {
        const velo_lang_type_t *rt = call->a->a->rtype;
        if (rt != NULL && rt->kind == VELO_LT_STRUCT && rt->sdecl != NULL) {
            d = method_lookup(rt->sdecl, call->a->text, call->a->text_len);
        }
    }
    return d != NULL && d->kind == VELO_AST_TASK_DECL ? d : NULL;
}

/* A method call whose method cannot be resolved (a protocol receiver): the
 * walks below take its TlsContext argument as FREED (a move) and never as a
 * borrow. */
static bool
unresolved_method(const velo_ast_node_t *call)
{
    return is_method_call(call) && call_task(call) == NULL;
}

static bool
is_free_decl(const velo_ast_node_t *d)
{
    return extern_cname_is(d, "velo_tls_ctx_free");
}

static bool
is_mint_decl(const velo_ast_node_t *d)
{
    return extern_cname_is(d, "velo_tls_server_ctx_new") ||
           extern_cname_is(d, "velo_tls_client_ctx_new") ||
           extern_cname_is(d, "velo_tls_client_ctx_system_new");
}

/* `accept_tls(ctx, s)` / `connect_tls(ctx, s, host)`: the two parking
 * natives that READ a context (argument 0) to begin a session. */
static bool
is_begin_decl(const velo_ast_node_t *d)
{
    if (d == NULL || !velo_lang_meta_is_native(d)) {
        return false;
    }
    const velo_lang_native_t *row =
        velo_lang_native_at(velo_lang_meta_native_index(d));
    return row != NULL && (row->park == VELO_NAT_PARK_TLS_ACCEPT ||
                           row->park == VELO_NAT_PARK_TLS_CONNECT);
}

/* The @p k-th PARAM node of @p d, or NULL. */
static const velo_ast_node_t *
nth_param(const velo_ast_node_t *d, int k)
{
    int seen = 0;
    for (size_t i = 0; k >= 0 && i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p == NULL || p->kind != VELO_AST_PARAM) {
            continue;
        }
        if (seen == k) {
            return p;
        }
        seen++;
    }
    return NULL;
}

static bool
param_is_ctx(const velo_ast_node_t *p)
{
    return p != NULL && p->a != NULL && tc_rtype_is_tls_ctx(p->a->rtype);
}

static bool
text_is(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, name, len) == 0;
}

static bool
ident_is(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_IDENT && text_is(n, name, len);
}

/* The argument VALUE of call item @p item (a keyword argument's value). */
static const velo_ast_node_t *
arg_value(const velo_ast_node_t *item)
{
    return item != NULL && item->kind == VELO_AST_KWARG ? item->a : item;
}

/* The parameter index call item @p i of @p call fills in task @p d: its
 * position among the positional items, or the parameter a keyword names; -1
 * when it cannot be told. */
static int
arg_param(const velo_ast_node_t *call, const velo_ast_node_t *d, size_t i)
{
    const velo_ast_node_t *item = call->items.items[i];
    if (item != NULL && item->kind == VELO_AST_KWARG) {
        int k = 0;
        for (size_t j = 0; j < d->items.count; j++) {
            const velo_ast_node_t *p = d->items.items[j];
            if (p == NULL || p->kind != VELO_AST_PARAM) {
                continue;
            }
            if (text_is(p, item->text, item->text_len)) {
                return k;
            }
            k++;
        }
        return -1;
    }
    /* A method's own parameter list starts with `self`; the receiver is
     * not among the call's items. */
    const velo_ast_node_t *p0 = nth_param(d, 0);
    int k = is_method_call(call) && p0 != NULL && p0->text_len == 4 &&
                    memcmp(p0->text, "self", 4) == 0
                ? 1
                : 0;
    for (size_t j = 0; j < i; j++) {
        const velo_ast_node_t *o = call->items.items[j];
        if (o != NULL && o->kind != VELO_AST_KWARG) {
            k++;
        }
    }
    return k;
}

/* Does subtree @p n mention the name (an IDENT read)? */
typedef struct {
    const char *name;
    uint32_t len;
} mentions_q_t;

static velo_ast_visit_t
mentions_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *name = ((mentions_q_t *)ctx)->name;
    uint32_t len = ((mentions_q_t *)ctx)->len;
    if (ident_is(n, name, len)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
mentions(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    mentions_q_t q = {name, len};
    return velo_ast_visit(n, mentions_visit, &q);
}

/* Does subtree @p n contain the node @p target? */
typedef struct {
    const velo_ast_node_t *target;
} contains_q_t;

static velo_ast_visit_t
contains_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *target = ((contains_q_t *)ctx)->target;
    if (n == target) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
contains(const velo_ast_node_t *n, const velo_ast_node_t *target)
{
    contains_q_t q = {target};
    return velo_ast_visit(n, contains_visit, &q);
}

/* A node kind whose `text` names something OTHER than a binding: a read, a
 * field or keyword name, a type, a literal's lexeme, a domain reference. */
static bool
text_not_a_binder(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_ATTR:
    case VELO_AST_KWARG:
    case VELO_AST_TYPE:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_FSTRING:
    case VELO_AST_DURATION:
    case VELO_AST_SPAWN:
    case VELO_AST_CANCEL:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        return true;
    default:
        return false;
    }
}

static bool
is_loop(const velo_ast_node_t *n)
{
    return n != NULL && (n->kind == VELO_AST_WHILE || n->kind == VELO_AST_FOR);
}

/* ---------------------------------------------------------- OWNING --- */

static bool param_owning(const velo_ast_node_t *d, int k, int depth);

/* Does passing the name as call item @p i of @p call hand it to something
 * that FREES it? */
static bool
arg_frees(const velo_ast_node_t *call, size_t i, int depth)
{
    if (unresolved_method(call)) {
        return true; /* the conservative answer: it may free it */
    }
    const velo_ast_node_t *d = call_task(call);
    if (d == NULL) {
        return false;
    }
    if (is_free_decl(d)) {
        return true;
    }
    if (d->b == NULL) {
        return false;
    }
    return param_owning(d, arg_param(call, d, i), depth);
}

/* Does subtree @p n free @p name or pass it to an owning parameter? */
typedef struct {
    const char *name;
    uint32_t len;
    int depth;
} frees_name_q_t;

static velo_ast_visit_t
frees_name_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *name = ((frees_name_q_t *)ctx)->name;
    uint32_t len = ((frees_name_q_t *)ctx)->len;
    int depth = ((frees_name_q_t *)ctx)->depth;
    if (n->kind == VELO_AST_CALL) {
        for (size_t i = 0; i < n->items.count; i++) {
            if (ident_is(arg_value(n->items.items[i]), name, len) &&
                arg_frees(n, i, depth)) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
frees_name(const velo_ast_node_t *n, const char *name, uint32_t len, int depth)
{
    frees_name_q_t q = {name, len, depth};
    return velo_ast_visit(n, frees_name_visit, &q);
}

/* Is parameter @p k of task @p d an OWNING TlsContext parameter? Beyond
 * TLSCTX_MAX_DEPTH: owning (the conservative answer for a move). */
static bool
param_owning(const velo_ast_node_t *d, int k, int depth)
{
    if (d == NULL || d->b == NULL) {
        return false;
    }
    const velo_ast_node_t *p = nth_param(d, k);
    if (!param_is_ctx(p)) {
        return false;
    }
    if (depth > TLSCTX_MAX_DEPTH) {
        return true;
    }
    return frees_name(d->b, p->text, p->text_len, depth + 1);
}

/* -------------------------------------------------------- BORROWING --- */

static bool param_borrowing(const velo_ast_node_t *d, int k, int depth);

/* One scan over a body for the uses of one name. */
typedef struct {
    const char *name;
    uint32_t len;
    int depth;
    /* The `with Domain` block that joins the child: inside it the name may
     * only be borrowed. NULL = everywhere (a callee's whole body). */
    const velo_ast_node_t *block;
    bool ok;
} use_scan_t;

/* Is passing the name as call item @p i of @p call a BORROW -- or, when
 * @p may_free (outside the joining block and every loop around it), a free
 * or a move? */
static bool
call_arg_ok(const use_scan_t *s, const velo_ast_node_t *call, size_t i,
            bool may_free)
{
    const velo_ast_node_t *d = call_task(call);
    if (d == NULL) {
        return false; /* a function value or a protocol method */
    }
    int k = arg_param(call, d, i);
    if (k == 0 && call->items.items[i]->kind != VELO_AST_KWARG &&
        is_begin_decl(d)) {
        return true;
    }
    if (d->b != NULL && k >= 0 && param_borrowing(d, k, s->depth + 1)) {
        return true;
    }
    return may_free &&
           (is_free_decl(d) || (d->b != NULL && param_owning(d, k, 0)));
}

/* scan_uses's per-node flags, carried as the velo_ast_walk tag. */
enum { SCAN_INSIDE = 1, SCAN_IN_LOOP = 2 };

static void
scan_uses_node(velo_ast_walk_t *walk, const velo_ast_node_t *n, uintptr_t tag,
               void *ctx)
{
    use_scan_t *s = ctx;
    bool inside = (tag & SCAN_INSIDE) != 0;
    bool in_loop = (tag & SCAN_IN_LOOP) != 0;
    if (!s->ok) {
        velo_ast_walk_stop(walk);
        return;
    }
    if (s->block != NULL && n == s->block) {
        inside = true;
    }
    if (s->block != NULL && !inside && is_loop(n) && contains(n, s->block)) {
        in_loop = true;
    }
    uintptr_t flags =
        (inside ? (uintptr_t)SCAN_INSIDE : 0) | (in_loop ? SCAN_IN_LOOP : 0);
    if (n->kind == VELO_AST_LAMBDA) {
        /* A capture can run anywhere -- inside the block, after a move. */
        if (mentions(n, s->name, s->len)) {
            s->ok = false;
        }
        return;
    }
    if (n->kind == VELO_AST_IDENT) {
        if (text_is(n, s->name, s->len)) {
            s->ok = false; /* a read none of the arms below accounted for */
        }
        return;
    }
    if (!text_not_a_binder(n) && text_is(n, s->name, s->len)) {
        /* A binding of the name. A LET outside the block is the owner's
         * (its provenance is checked separately); anything else -- a loop
         * variable, a capture, a lambda parameter -- may bind it to a value
         * another name reaches. */
        if (inside || n->kind != VELO_AST_LET) {
            s->ok = false;
            return;
        }
        velo_ast_walk_push(walk, n->b, flags);
        return;
    }
    if (n->kind == VELO_AST_ASSIGN && ident_is(n->a, s->name, s->len)) {
        if (inside) {
            s->ok = false;
            return;
        }
        velo_ast_walk_push(walk, n->b, flags);
        return;
    }
    if (n->kind == VELO_AST_BINARY &&
        (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
        ((ident_is(n->a, s->name, s->len) && n->b != NULL &&
          n->b->kind == VELO_AST_NONE) ||
         (ident_is(n->b, s->name, s->len) && n->a != NULL &&
          n->a->kind == VELO_AST_NONE))) {
        return; /* a None test reads nothing through the handle */
    }
    if (n->kind == VELO_AST_CALL) {
        /* The verdict is one AND over every use, so an argument handed
         * straight to the callee is judged as it is queued. */
        velo_ast_walk_push(walk, n->a, flags);
        for (size_t i = 0; i < n->items.count && s->ok; i++) {
            const velo_ast_node_t *item = n->items.items[i];
            if (ident_is(arg_value(item), s->name, s->len)) {
                if (!call_arg_ok(s, n, i, !inside && !in_loop)) {
                    s->ok = false;
                }
                continue;
            }
            velo_ast_walk_push(walk, item, flags);
        }
        return;
    }
    velo_ast_walk_push_children(walk, n, flags);
}

/* @p inside: within the joining block (or a callee body). @p in_loop: within
 * a loop that encloses the joining block (its next pass spawns again). */
static void
scan_uses(use_scan_t *s, const velo_ast_node_t *n, bool inside, bool in_loop)
{
    uintptr_t flags =
        (inside ? (uintptr_t)SCAN_INSIDE : 0) | (in_loop ? SCAN_IN_LOOP : 0);
    if (velo_ast_walk(n, flags, scan_uses_node, s) && s->ok) {
        s->ok = false; /* out of memory: not proven */
    }
}

/* Is parameter @p k of task @p d a BORROWING TlsContext parameter? Beyond
 * TLSCTX_MAX_DEPTH: not borrowing (the conservative answer for a site). */
static bool
param_borrowing(const velo_ast_node_t *d, int k, int depth)
{
    if (d == NULL || d->b == NULL || depth > TLSCTX_MAX_DEPTH) {
        return false;
    }
    const velo_ast_node_t *p = nth_param(d, k);
    if (!param_is_ctx(p)) {
        return false;
    }
    use_scan_t s = {p->text, p->text_len, depth, NULL, true};
    scan_uses(&s, d->b, true, false);
    return s.ok;
}

/* Is every binding of @p name in subtree @p n a LET/ASSIGN from a
 * context-minting call or None? @p *count gets the number of bindings. */
typedef struct {
    const char *name;
    uint32_t len;
    int *count;
} minted_walk_t;

static velo_ast_visit_t
bindings_minted_visit(const velo_ast_node_t *n, void *ctx)
{
    const minted_walk_t *w = ctx;
    const velo_ast_node_t *rhs = NULL;
    bool binds = false;
    if (!text_not_a_binder(n) && text_is(n, w->name, w->len)) {
        if (n->kind != VELO_AST_LET) {
            /* a loop variable, a capture, a parameter... */
            return VELO_AST_VISIT_STOP;
        }
        binds = true;
        rhs = n->b;
    } else if (n->kind == VELO_AST_ASSIGN && ident_is(n->a, w->name, w->len)) {
        binds = true;
        rhs = n->b;
    }
    if (binds) {
        (*w->count)++;
        if (rhs != NULL && rhs->kind == VELO_AST_TRYPROP) {
            rhs = rhs->a;
        }
        bool minted =
            rhs == NULL || rhs->kind == VELO_AST_NONE ||
            (rhs->kind == VELO_AST_CALL && is_mint_decl(call_task(rhs)));
        if (!minted) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
bindings_minted(const velo_ast_node_t *n, const char *name, uint32_t len,
                int *count)
{
    minted_walk_t w = {name, len, count};
    return !velo_ast_visit(n, bindings_minted_visit, &w);
}

/* The index of @p owner's parameter named @p name, or -1. */
static int
param_index(const velo_ast_node_t *owner, const char *name, uint32_t len)
{
    int k = 0;
    for (size_t i = 0; i < owner->items.count; i++) {
        const velo_ast_node_t *p = owner->items.items[i];
        if (p == NULL || p->kind != VELO_AST_PARAM) {
            continue;
        }
        if (text_is(p, name, len)) {
            return k;
        }
        k++;
    }
    return -1;
}

/* The proven-kept-alive (owner, parameter) pairs of ONE admission query.
 * param_kept_alive walks the whole program per call and recurses
 * into each caller's own parameters, so a call graph where every level is
 * called from two places in the next repeated the same question 4^n times.
 * Only a TRUE answer is remembered: it is monotone in the depth budget (proven
 * with less budget left, it holds with more), while a FALSE one may be a depth
 * cut-off that a shallower path would not hit. A full table just stops
 * remembering (back to the exponential walk past 64 distinct pairs); it
 * never changes an answer. */
#define TLSCTX_MAX_MEMO 64
typedef struct {
    const velo_ast_node_t *owner[TLSCTX_MAX_MEMO];
    int k[TLSCTX_MAX_MEMO];
    int count;
} kept_memo_t;

static bool borrow_ok_at(const velo_ast_node_t *program,
                         const velo_ast_node_t *owner,
                         const velo_ast_node_t *block,
                         const velo_ast_node_t *call, size_t k, int depth,
                         kept_memo_t *memo);

/* The program-wide half of a BORROWED spawner parameter (keep_walk). */
typedef struct {
    const velo_ast_node_t *program;
    const velo_ast_node_t *target; /* the owner task */
    int k;
    int depth;
    kept_memo_t *memo;
    const velo_ast_node_t *site_owner;
    const velo_ast_node_t *withs[TLSCTX_MAX_WITHS];
    int nwiths;
    bool ok;
} keep_t;

/* keep_walk's tag: the walked node's parent, or this for the node's EXIT
 * step (its `with` block is popped once its subtree is done). */
#define KEEP_EXIT ((uintptr_t)1)

static void
keep_walk_node(velo_ast_walk_t *walk, const velo_ast_node_t *n, uintptr_t tag,
               void *ctx)
{
    keep_t *w = ctx;
    if (tag == KEEP_EXIT) {
        w->nwiths--;
        return;
    }
    const velo_ast_node_t *parent = (const velo_ast_node_t *)tag;
    if (!w->ok) {
        velo_ast_walk_stop(walk);
        return;
    }
    if (n->kind == VELO_AST_IDENT && n->resolved_decl == w->target &&
        (parent == NULL || parent->kind != VELO_AST_CALL || parent->a != n)) {
        w->ok = false; /* the task taken as a value: not followable */
        return;
    }
    if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
        n->a->kind == VELO_AST_CALL && call_task(n->a) == w->target) {
        const velo_ast_node_t *block = NULL;
        for (int i = w->nwiths; i-- > 0;) {
            if (n->text != NULL && text_is(w->withs[i], n->text, n->text_len)) {
                block = w->withs[i]->b;
                break;
            }
        }
        if (block == NULL ||
            !borrow_ok_at(w->program, w->site_owner, block, n->a, (size_t)w->k,
                          w->depth + 1, w->memo)) {
            w->ok = false;
            return;
        }
    }
    if (n->kind == VELO_AST_CALL && call_task(n) == w->target &&
        (parent == NULL || parent->kind != VELO_AST_SPAWN || parent->a != n) &&
        !borrow_ok_at(w->program, w->site_owner, n, n, (size_t)w->k,
                      w->depth + 1, w->memo)) {
        /* A SYNCHRONOUS call (a method call included) LENDS its argument
         * too: the caller is suspended, but whoever lent the CALLER that
         * name is not -- the same rule applies, with the call itself as
         * the joining block. */
        w->ok = false;
        return;
    }
    velo_ast_walk_push_children(walk, n, (uintptr_t)n);
    if (n->kind == VELO_AST_WITH && w->nwiths < TLSCTX_MAX_WITHS) {
        w->withs[w->nwiths++] = n;
        velo_ast_walk_push(walk, n, KEEP_EXIT);
    }
}

static void
keep_walk(keep_t *w, const velo_ast_node_t *n, const velo_ast_node_t *parent)
{
    int nwiths = w->nwiths;
    if (velo_ast_walk(n, (uintptr_t)parent, keep_walk_node, w)) {
        w->ok = false;
    }
    w->nwiths = nwiths; /* a refusal ends the walk early */
}

/* May @p owner's BORROWED parameter @p k be freed while @p owner runs? Every
 * site that reaches @p owner -- a SPAWN (until its `with Domain` block joins
 * it) or a synchronous CALL (for the call's duration) -- must itself keep
 * its argument alive (borrow_ok_at, recursively through the caller's own
 * parameters). A reference to @p owner as a VALUE (callable or spawnable
 * through a function value) cannot be followed: refused. */
static bool
param_kept_alive(const velo_ast_node_t *program, const velo_ast_node_t *owner,
                 int k, int depth, kept_memo_t *memo)
{
    if (program == NULL || depth > TLSCTX_MAX_DEPTH) {
        return false;
    }
    for (int i = 0; i < memo->count; i++) {
        if (memo->owner[i] == owner && memo->k[i] == k) {
            return true;
        }
    }
    keep_t w;
    memset(&w, 0, sizeof w);
    w.program = program;
    w.target = owner;
    w.k = k;
    w.depth = depth;
    w.memo = memo;
    w.ok = true;
    for (size_t i = 0; i < program->items.count && w.ok; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d == NULL) {
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL) {
            w.site_owner = d;
            w.nwiths = 0;
            keep_walk(&w, d->b, NULL);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && w.ok; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (md != NULL && md->kind == VELO_AST_TASK_DECL) {
                    w.site_owner = md;
                    w.nwiths = 0;
                    keep_walk(&w, md->b, NULL);
                }
            }
        }
    }
    if (w.ok && memo->count < TLSCTX_MAX_MEMO) {
        memo->owner[memo->count] = owner;
        memo->k[memo->count] = k;
        memo->count++;
    }
    return w.ok;
}

/* THE ADMISSION RULE. @p call's argument for parameter @p k (@p call is a
 * spawn's CALL, or a synchronous call lending its caller's name, whose
 * @p block is then the call itself) is kept alive when:
 *   - the child's parameter BORROWS (param_borrowing);
 *   - the argument is a positional plain name;
 *   - the name is a local bound only by LET/ASSIGN from a minting call (or
 *     None) and never by any other binding form, or a parameter of @p owner
 *     that the owner OWNS (moved in: no other live name) or that every
 *     spawn of the owner keeps alive in turn (param_kept_alive);
 *   - inside @p block (the `with Domain` block the spawn is `inside`, which
 *     joins the child) the name is only borrowed, never captured by a
 *     lambda, and outside it -- and outside every loop around it, whose next
 *     pass would spawn again -- it is at most freed or moved, never
 *     aliased. */
static bool
borrow_ok_at(const velo_ast_node_t *program, const velo_ast_node_t *owner,
             const velo_ast_node_t *block, const velo_ast_node_t *call,
             size_t k, int depth, kept_memo_t *memo)
{
    if (owner == NULL || owner->b == NULL || block == NULL || call == NULL ||
        call->kind != VELO_AST_CALL || depth > TLSCTX_MAX_DEPTH) {
        return false;
    }
    const velo_ast_node_t *d = call_task(call);
    if (d == NULL) {
        return false;
    }
    const velo_ast_node_t *arg = NULL;
    for (size_t i = 0; i < call->items.count; i++) {
        if (call->items.items[i]->kind != VELO_AST_KWARG &&
            arg_param(call, d, i) == (int)k) {
            arg = call->items.items[i];
        }
    }
    if (arg == NULL || arg->kind != VELO_AST_IDENT ||
        !param_borrowing(d, (int)k, 0)) {
        return false;
    }
    int nbind = 0;
    if (!bindings_minted(owner->b, arg->text, arg->text_len, &nbind)) {
        return false;
    }
    int pk = param_index(owner, arg->text, arg->text_len);
    if (pk < 0) {
        if (nbind == 0) {
            return false; /* a capture or a module-level name */
        }
    } else if (nbind > 0 ||
               (!param_owning(owner, pk, 0) &&
                !param_kept_alive(program, owner, pk, depth + 1, memo))) {
        return false;
    }
    use_scan_t s = {arg->text, arg->text_len, 0, block, true};
    scan_uses(&s, owner->b, false, false);
    return s.ok;
}

bool
tc_tls_ctx_spawn_borrow_ok(const velo_ast_node_t *program,
                           const velo_ast_node_t *owner,
                           const velo_ast_node_t *block,
                           const velo_ast_node_t *spawn, size_t k)
{
    if (spawn == NULL || spawn->kind != VELO_AST_SPAWN ||
        is_method_call(spawn->a)) {
        return false;
    }
    kept_memo_t memo;
    memo.count = 0;
    return borrow_ok_at(program, owner, block, spawn->a, k, 0, &memo);
}

/* ------------------------------------------------------------- MOVES --- */

/* The root-to-@p target path under @p n into @p path (its length in
 * @p *len); false when not found or deeper than TLSCTX_MAX_PATH. */
static bool
path_to(const velo_ast_node_t *n, const velo_ast_node_t *target,
        const velo_ast_node_t **path, int *len)
{
    if (n == NULL || *len >= TLSCTX_MAX_PATH) {
        return false;
    }
    path[(*len)++] = n;
    if (n == target) {
        return true;
    }
    if (path_to(n->a, target, path, len) || path_to(n->b, target, path, len) ||
        path_to(n->c, target, path, len)) {
        return true;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (path_to(n->items.items[i], target, path, len)) {
            return true;
        }
    }
    (*len)--;
    return false;
}

static bool
after(const velo_ast_node_t *x, const velo_ast_node_t *y)
{
    return x->line > y->line || (x->line == y->line && x->col > y->col);
}

static bool ordered_paths(const velo_ast_node_t *body,
                          const velo_ast_node_t *move,
                          const velo_ast_node_t *use,
                          const velo_ast_node_t **pm,
                          const velo_ast_node_t **pu, int *plm, int *plu);

/* Can @p use run after @p move? Not when they sit in different arms of one
 * `if`/`match`/`select` (mutually exclusive), nor when @p use comes first in
 * source order and no loop encloses both. Unlocated: yes (conservative). */
static bool
ordered(const velo_ast_node_t *body, const velo_ast_node_t *move,
        const velo_ast_node_t *use)
{
    /* Heap, not stack or static: two 4 KiB paths would crowd the
     * checker's frame budget, and a static is shared between schedulers. */
    const velo_ast_node_t **pm = (const velo_ast_node_t **)malloc(
        (size_t)2 * TLSCTX_MAX_PATH * sizeof *pm);
    if (pm == NULL) {
        return true; /* OOM: the conservative answer */
    }
    const velo_ast_node_t **pu = pm + TLSCTX_MAX_PATH;
    int lm = 0;
    int lu = 0;
    bool r = ordered_paths(body, move, use, pm, pu, &lm, &lu);
    free((void *)pm);
    return r;
}

/* ordered()'s body over caller-owned path buffers. O(body) per call, and
 * ordered() runs once per read of a moved name: deliberately simple, since a
 * body moves a context once or twice. */
static bool
ordered_paths(const velo_ast_node_t *body, const velo_ast_node_t *move,
              const velo_ast_node_t *use, const velo_ast_node_t **pm,
              const velo_ast_node_t **pu, int *plm, int *plu)
{
    if (!path_to(body, move, pm, plm) || !path_to(body, use, pu, plu)) {
        return true;
    }
    int lm = *plm;
    int lu = *plu;
    int i = 0;
    while (i < lm && i < lu && pm[i] == pu[i]) {
        i++;
    }
    const velo_ast_node_t *lca = i > 0 ? pm[i - 1] : NULL;
    if (lca != NULL && i < lm && i < lu) {
        const velo_ast_node_t *cm = pm[i];
        const velo_ast_node_t *cu = pu[i];
        bool arms = lca->kind == VELO_AST_IF || lca->kind == VELO_AST_MATCH ||
                    lca->kind == VELO_AST_SELECT;
        if (arms && cm != cu && cm != lca->a && cu != lca->a) {
            return false;
        }
    }
    if (after(use, move)) {
        return true;
    }
    for (int j = 0; j < i; j++) {
        if (is_loop(pm[j])) {
            return true; /* the next pass reads it after the move */
        }
    }
    return false;
}

/* A rebinding of the moved name lexically between @p move and @p use. */
typedef struct {
    const velo_ast_node_t *move;
    const velo_ast_node_t *use;
} rebound_between_q_t;

static velo_ast_visit_t
rebound_between_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *move = ((rebound_between_q_t *)ctx)->move;
    const velo_ast_node_t *use = ((rebound_between_q_t *)ctx)->use;
    if (((n->kind == VELO_AST_LET && text_is(n, move->text, move->text_len)) ||
         (n->kind == VELO_AST_ASSIGN &&
          ident_is(n->a, move->text, move->text_len))) &&
        after(n, move) && !after(n, use)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
rebound_between(const velo_ast_node_t *n, const velo_ast_node_t *move,
                const velo_ast_node_t *use)
{
    rebound_between_q_t q = {move, use};
    return velo_ast_visit(n, rebound_between_visit, &q);
}

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *body;
    const velo_ast_node_t *move;   /* the moved argument (an IDENT) */
    const velo_ast_node_t *callee; /* the owning task it was moved into */
} move_t;

/* Refuse every read of @p m's name that can run after the move, and every
 * lambda capture of it. */
static void
check_reads_node(velo_ast_walk_t *walk, const velo_ast_node_t *n, uintptr_t tag,
                 void *ctx)
{
    move_t *m = ctx;
    bool in_lambda = tag != 0;
    if (m->tc->failed) {
        return;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        in_lambda = true;
    }
    if (n != m->move && ident_is(n, m->move->text, m->move->text_len) &&
        (in_lambda || (ordered(m->body, m->move, n) &&
                       !rebound_between(m->body, m->move, n)))) {
        tc_fail(m->tc, VELO_ERROR_LANG_TYPE, n,
                in_lambda ? "'%.*s' is captured by a lambda but moved into "
                            "'%.*s' at line %u, which frees the TlsContext "
                            "(DEC-460-1, gitea #460) -- the lambda could run "
                            "after the free"
                          : "'%.*s' was moved into '%.*s' at line %u, which "
                            "frees the TlsContext (DEC-460-1, gitea #460) -- "
                            "it cannot be used again here; let that task own "
                            "it",
                (int)n->text_len, n->text, (int)m->callee->text_len,
                m->callee->text, m->move->line);
        return;
    }
    velo_ast_walk_push_children(walk, n, in_lambda ? 1 : 0);
}

static void
check_reads(move_t *m, const velo_ast_node_t *n, bool in_lambda)
{
    (void)velo_ast_walk(n, in_lambda ? 1 : 0, check_reads_node, m);
}

/* Does subtree @p n hold a node of kind @p kind? */
typedef struct {
    velo_ast_kind_t kind;
} has_kind_q_t;

static velo_ast_visit_t
has_kind_visit(const velo_ast_node_t *n, void *ctx)
{
    velo_ast_kind_t kind = ((has_kind_q_t *)ctx)->kind;
    if (n->kind == kind) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
has_kind(const velo_ast_node_t *n, velo_ast_kind_t kind)
{
    has_kind_q_t q = {kind};
    return velo_ast_visit(n, has_kind_visit, &q);
}

/* Does loop @p path[j] bind the moved name again UNCONDITIONALLY before its
 * next pass: a LET/ASSIGN that is a DIRECT statement of the loop body after
 * the statement holding the move, in a body with no `continue` (which could
 * skip it)? A rebinding under an `if` does not count. */
static bool
loop_rebinds(const velo_ast_node_t *const *path, int len, int j,
             const velo_ast_node_t *arg)
{
    const velo_ast_node_t *loop = path[j];
    const velo_ast_node_t *body =
        loop->kind == VELO_AST_WHILE ? loop->b : loop->c;
    if (body == NULL || body->kind != VELO_AST_BLOCK || j + 2 >= len ||
        path[j + 1] != body || has_kind(body, VELO_AST_CONTINUE)) {
        return false;
    }
    const velo_ast_node_t *stmt = path[j + 2];
    bool seen = false;
    for (size_t i = 0; i < body->items.count; i++) {
        const velo_ast_node_t *st = body->items.items[i];
        if (st == stmt) {
            seen = true;
            continue;
        }
        if (seen && st != NULL &&
            ((st->kind == VELO_AST_LET &&
              text_is(st, arg->text, arg->text_len)) ||
             (st->kind == VELO_AST_ASSIGN &&
              ident_is(st->a, arg->text, arg->text_len)))) {
            return true;
        }
    }
    return false;
}

/* The first SPAWN in @p n, lexically before @p move, that hands the moved
 * name to its child and whose child may still be RUNNING at @p move, or NULL.
 *
 * A spawn made `inside` a domain bound by a NESTED `with` block that does not
 * contain @p move is already JOINED when that block ends, so by @p move its
 * child is done: such a spawn does not lend. @p joined lists the
 * domain names bound by the nested `with` blocks entered on the way down (a
 * block that contains @p move is not listed: its children are joined only
 * after the move, and it is path[j] of its own iteration in check_move). A
 * spawn into an OUTER domain from inside a nested block names a domain not in
 * the list, so it still lends. */
typedef struct {
    const velo_ast_node_t *with[TLSCTX_MAX_WITHS];
    int count;
} joined_t;

typedef struct {
    const velo_ast_node_t *move;
    joined_t *joined;
    const velo_ast_node_t *hit;
} lending_walk_t;

/* lending_spawn_before's tag for a node's EXIT step: its `with` block is
 * popped once its subtree is done. */
#define LENDING_EXIT ((uintptr_t)1)

static void
lending_spawn_node(velo_ast_walk_t *walk, const velo_ast_node_t *n,
                   uintptr_t tag, void *ctx)
{
    lending_walk_t *w = ctx;
    const velo_ast_node_t *move = w->move;
    joined_t *joined = w->joined;
    if (tag == LENDING_EXIT) {
        joined->count--;
        return;
    }
    if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
        n->a->kind == VELO_AST_CALL && after(move, n) && !contains(n, move)) {
        bool is_joined = false;
        for (int j = 0; j < joined->count && n->text != NULL; j++) {
            if (text_is(joined->with[j], n->text, n->text_len)) {
                is_joined = true;
                break;
            }
        }
        for (size_t i = 0; !is_joined && i < n->a->items.count; i++) {
            if (ident_is(arg_value(n->a->items.items[i]), move->text,
                         move->text_len)) {
                w->hit = n;
                velo_ast_walk_stop(walk);
                return;
            }
        }
    }
    velo_ast_walk_push_children(walk, n, 0);
    if (n->kind == VELO_AST_WITH && !contains(n, move) &&
        joined->count < TLSCTX_MAX_WITHS) {
        joined->with[joined->count++] = n;
        velo_ast_walk_push(walk, n, LENDING_EXIT);
    }
}

static const velo_ast_node_t *
lending_spawn_before(const velo_ast_node_t *n, const velo_ast_node_t *move,
                     joined_t *joined)
{
    int depth_in = joined->count;
    lending_walk_t w = {move, joined, NULL};
    (void)velo_ast_walk(n, 0, lending_spawn_node, &w);
    /* A hit ends the walk early: pop what it left pushed. */
    joined->count = depth_in;
    return w.hit;
}

/* Check one move: not inside a loop that does not rebind the name, not while
 * a task spawned earlier in an enclosing (still unjoined) `with` block may
 * hold the name, no read that can follow it, no lambda capture. */
static void
check_move(tc_t *tc, const velo_ast_node_t *body, const velo_ast_node_t *arg,
           const velo_ast_node_t *callee)
{
    const velo_ast_node_t **path = (const velo_ast_node_t **)malloc(
        (size_t)TLSCTX_MAX_PATH * sizeof *path);
    int len = 0;
    if (path != NULL && path_to(body, arg, path, &len)) {
        for (int j = 0; j < len && !tc->failed; j++) {
            if (is_loop(path[j]) && !loop_rebinds(path, len, j, arg)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                        "'%.*s' is moved into '%.*s', which frees the "
                        "TlsContext (DEC-460-1, gitea #460), inside a loop "
                        "that does not bind it again on every pass -- the "
                        "next pass would move a freed context",
                        (int)arg->text_len, arg->text, (int)callee->text_len,
                        callee->text);
                break;
            }
            joined_t joined;
            joined.count = 0;
            const velo_ast_node_t *sp =
                path[j]->kind == VELO_AST_WITH
                    ? lending_spawn_before(path[j]->b, arg, &joined)
                    : NULL;
            if (sp != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                        "'%.*s' is moved into '%.*s', which frees the "
                        "TlsContext (DEC-460-1, gitea #460), while the task "
                        "spawned with it at line %u may still be running -- "
                        "move it after the `with` block that joins that task",
                        (int)arg->text_len, arg->text, (int)callee->text_len,
                        callee->text, sp->line);
                break;
            }
        }
    }
    free((void *)path);
    if (tc->failed) {
        return;
    }
    move_t m = {tc, body, arg, callee};
    check_reads(&m, body, false);
}

/* Find every move in @p n (a TlsContext argument handed to a task parameter
 * that frees it -- `close_context` itself is the free, not a move) and check
 * it. */
static void
find_moves(tc_t *tc, const velo_ast_node_t *body, const velo_ast_node_t *n)
{
    if (n == NULL || tc->failed) {
        return;
    }
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *d = call_task(n);
        bool any = unresolved_method(n);
        /* What the messages name: the task, or an unresolved method's
         * name (its ATTR callee). */
        const velo_ast_node_t *who = d != NULL ? d : n->a;
        for (size_t i = 0; (any || (d != NULL && d->b != NULL)) &&
                           i < n->items.count && !tc->failed;
             i++) {
            const velo_ast_node_t *a = arg_value(n->items.items[i]);
            if (a == NULL || !tc_rtype_is_tls_ctx(a->rtype) ||
                !arg_frees(n, i, 0)) {
                continue;
            }
            if (a->kind == VELO_AST_CALL && is_mint_decl(call_task(a))) {
                continue; /* a fresh context: nothing else names it */
            }
            if (a->kind != VELO_AST_IDENT) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "a TlsContext passed to '%.*s' must be a plain "
                        "variable: '%.*s' frees it (DEC-460-1, gitea #460), "
                        "so a field or an element would still name a freed "
                        "context",
                        (int)who->text_len, who->text, (int)who->text_len,
                        who->text);
                return;
            }
            check_move(tc, body, a, who);
        }
    }
    if (n->kind == VELO_AST_BINARY && n->a != NULL &&
        n->a->kind == VELO_AST_BINARY) {
        /* A flat operator chain: the leftmost operand first,
         * then each node's remaining children bottom-up -- the order the
         * recursion below visits them in. */
        const velo_ast_node_t **spine = NULL;
        size_t ns = 0;
        if (!velo_ast_spine_collect(n, &spine, &ns)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
            return;
        }
        find_moves(tc, body, spine[ns - 1]->a);
        for (size_t k = ns; k-- > 0;) {
            find_moves(tc, body, spine[k]->b);
            find_moves(tc, body, spine[k]->c);
            for (size_t i = 0; i < spine[k]->items.count; i++) {
                find_moves(tc, body, spine[k]->items.items[i]);
            }
        }
        free((void *)spine);
        return;
    }
    find_moves(tc, body, n->a);
    find_moves(tc, body, n->b);
    find_moves(tc, body, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        find_moves(tc, body, n->items.items[i]);
    }
}

void
tc_check_tls_ctx_moves(tc_t *tc, const velo_ast_node_t *program)
{
    if (tc->failed || tc->types == NULL || program == NULL) {
        return;
    }
    for (size_t i = 0; i < program->items.count && !tc->failed; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d == NULL) {
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL) {
            find_moves(tc, d->b, d->b);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count && !tc->failed; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (md != NULL && md->kind == VELO_AST_TASK_DECL) {
                    find_moves(tc, md->b, md->b);
                }
            }
        }
    }
}
