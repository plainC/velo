/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/ast_verify.h"

#include <stdlib.h>

#include "velo/lang/ast.h"   /* velo_ast_with_session */
#include "velo/lang/dtype.h" /* VELO_TENSOR_MAX_RANK */
#include "velo/lang/token.h" /* VELO_TOK_KW_ERROR */
#include "velo/lang/type.h"  /* VELO_LT_FUNC (a call through a value) */

/* ---- violation collection ------------------------------------------------
 */

typedef struct {
    velo_ast_verify_result_t *out; /* may be NULL: bool-only caller */
    bool ok;
} vctx_t;

static void
report(vctx_t *ctx, const velo_ast_node_t *node, const char *rule)
{
    ctx->ok = false;
    if (ctx->out == NULL) {
        return;
    }
    velo_ast_verify_result_t *out = ctx->out;
    if (out->count == out->cap) {
        size_t ncap = out->cap == 0 ? 16 : out->cap * 2;
        velo_ast_verify_violation_t *grown =
            (velo_ast_verify_violation_t *)realloc(out->items,
                                                   ncap * sizeof(*grown));
        if (grown == NULL) {
            return; /* best-effort: drop the report rather than crash */
        }
        out->items = grown;
        out->cap = ncap;
    }
    out->items[out->count].node = node;
    out->items[out->count].rule = rule;
    out->count++;
}

void
velo_ast_verify_result_destroy(velo_ast_verify_result_t *out)
{
    if (out == NULL) {
        return;
    }
    free(out->items);
    out->items = NULL;
    out->count = 0;
    out->cap = 0;
}

/* ---- the expression-kind set ----------------------------------------------
 *
 * Every node kind `check_expr`/`check_expr_impl` (typecheck_expr.c)
 * dispatches on -- i.e. every kind check_expr() is ever called ON -- gets a
 * non-NULL rtype on a successful recording check, by construction: check_expr's
 * wrapper calls record_node_type unconditionally and ALSO rejects (tc_fail) a
 * residual TY_ANY, so a node of one of these kinds that survives a
 * successful check always has a projected, non-ANY rtype. This set mirrors
 * that switch's case list (typecheck_expr.c:check_expr_impl) -- keep the two in
 * sync if a kind is ever added there. KWARG is deliberately excluded: it
 * reaches check_expr only on a MISPLACED keyword argument, which is always a
 * type error, so no KWARG node is ever rtype-stamped on a successful check
 * (its own `a`, the value expression, is checked and stamped separately by
 * the call-argument binding path, and IS in this set).
 *
 * BARE LITERAL KINDS (INT/FLOAT/STRING/CHAR/FSTRING/DURATION/BOOL/NONE) are
 * DELIBERATELY EXCLUDED, narrowing the contract from an earlier cut that
 * included them: a special-form constructor's own compile-time-constant
 * argument is read directly off the node (its text, or a parsed int), never
 * through check_expr, matching the pattern this file's walk_expr_ex comment
 * documents for a CALL's callee -- confirmed empirically for `Chan(1)`'s
 * capacity literal (check_call_special_forms' "N a positive int LITERAL"
 * rule reads it by hand) and for an `Array[F32](n)`/`Tensor[F32,[2]]()`
 * bracket's shape dims (handled separately below by not walking the bracket
 * at all). Unlike IDENT/CALL/ATTR, a literal's OWN KIND already names its
 * type (INT -> int, STRING -> str, ...), so a backend reading ->text instead
 * of ->rtype for one of these loses nothing a stamp would have given it --
 * this is why the exclusion is sound rather than merely convenient. */
static bool
is_expr_kind(velo_ast_kind_t k)
{
    switch (k) {
    case VELO_AST_IDENT:
    case VELO_AST_BINARY:
    case VELO_AST_CHAIN:
    case VELO_AST_CHAIN_REF:
    case VELO_AST_UNARY:
    case VELO_AST_AWAIT:
    case VELO_AST_CALL:
    case VELO_AST_LAMBDA:
    case VELO_AST_ATTR:
    case VELO_AST_INDEX:
    case VELO_AST_SLICE:
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
    case VELO_AST_COMPREHENSION:
    case VELO_AST_TRYPROP:
    case VELO_AST_SPAWN:
    case VELO_AST_COND:
        return true;
    default:
        return false;
    }
}

static void walk_expr(vctx_t *ctx, const velo_ast_node_t *n);
static void walk_pattern(vctx_t *ctx, const velo_ast_node_t *pat);
static void walk_block(vctx_t *ctx, const velo_ast_node_t *block);
static void walk_stmt(vctx_t *ctx, const velo_ast_node_t *n);
static void walk_task(vctx_t *ctx, const velo_ast_node_t *task);

/* True exactly where the checker's resolved_decl/aux doc (ast.h) says a
 * CALL's @c aux is a @ref velo_ast_call_kind_t rather than a method call's
 * receiver struct index -- callee is a plain IDENT (a flat call), or an ATTR
 * tagged MODULE_MEMBER (a dotted module call). Mirrors codegen.c's
 * call_is_user_task/call_is exactly (deliberately re-implemented here rather
 * than shared: ast_verify is a leaf of the AST layer, with no dependency on
 * either backend). */
static bool
call_kind_is_task_shaped(const velo_ast_node_t *call)
{
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL) {
        return false;
    }
    if (call->a->kind == VELO_AST_IDENT) {
        return true;
    }
    return call->a->kind == VELO_AST_ATTR &&
           call->a->aux == VELO_AST_ATTR_MODULE_MEMBER;
}

/* Queue @p n as an ordinary expression child of the node being walked. */
static void
wx_push(velo_ast_walk_t *kids, const velo_ast_node_t *n)
{
    velo_ast_walk_push(kids, n, 1);
}

/* Queue @p n as a SELECTOR child: walked, its own rtype not required. */
static void
wx_push_sel(velo_ast_walk_t *kids, const velo_ast_node_t *n)
{
    velo_ast_walk_push(kids, n, 0);
}

/* @p require_self: whether THIS node (not its children) must carry rtype if
 * its kind is in the expression-kind set. False for exactly two positions
 * where the checker calls a sub-helper DIRECTLY instead of through
 * check_expr's wrapper, so record_node_type never runs on the node itself
 * even though it is fully, successfully checked:
 *
 *   - a CALL's callee naming a TASK/builtin (an IDENT/ATTR is a SELECTOR,
 *     not a value read through check_expr -- check_call reads its text/aux
 *     directly). Confirmed empirically (modules/vhello/vhello.velo's
 *     `print`/`range`/`total` callees) before being narrowed here.
 *   - a SPAWN's call target (typecheck_expr.c's VELO_AST_SPAWN arm calls
 *     check_call(tc, node->a) directly -- never check_expr(tc, node->a) --
 *     so the inner CALL node itself gets no rtype, though its OWN callee
 *     and arguments are still checked normally within that call).
 *
 * Both are narrow, confirmed exemptions from the general rule, not a
 * loosening of it: the exempted node's resolved_decl/aux (set directly by
 * check_call's own body, independent of record_node_type) are still
 * checked, and its children recurse with the ordinary rtype requirement
 * restored.
 *
 * KNOWN GAP (a review finding, deliberately left open rather
 * than risk a new false positive): a CALL's callee is ALSO never required
 * here when it is a plain IDENT naming a LOCAL FUNCTION VALUE rather than a
 * task (`h(1)` where `h: (int)->int` is a local) -- but THAT shape's callee
 * genuinely DOES get rtype, via a third, separate call (typecheck_call.c's
 * dynamic-callee arm, `record_node_type(tc, callee, csym->ty)`), which
 * codegen_gate.c's CT_FUNC call-arm depends on. Telling the two IDENT-
 * callee shapes apart from the AST alone would mean re-deriving the
 * checker's own shadow/symbol-table resolution -- exactly the pattern this
 * contract exists to stop a backend from doing -- so this walker does not
 * attempt it, and a regression that stopped stamping this one shape would
 * not be caught here today. See docs/lang/resolved-ast.md's exemption
 * table for the full writeup. */
static void
walk_expr_node(velo_ast_walk_t *kids, const velo_ast_node_t *n, uintptr_t tag,
               void *vctx)
{
    vctx_t *ctx = vctx;
    bool require_self = tag != 0;
    if (require_self && is_expr_kind(n->kind) && n->rtype == NULL) {
        report(ctx, n,
               "expression node has no rtype after a successful "
               "recording check");
    }
    switch (n->kind) {
    case VELO_AST_CALL: {
        /* resolved_decl: non-NULL and a TASK_DECL exactly when aux reads as
         * VELO_AST_CALL_USER_TASK under a task-shaped callee; non-NULL and
         * a STRUCT_DECL exactly when it reads as VELO_AST_CALL_STRUCT_CTOR;
         * NULL otherwise (ast.h's resolved_decl doc, first
         * bullet). */
        bool user_task = call_kind_is_task_shaped(n) &&
                         n->aux == (int32_t)VELO_AST_CALL_USER_TASK;
        bool ctor = call_kind_is_task_shaped(n) &&
                    n->aux == (int32_t)VELO_AST_CALL_STRUCT_CTOR;
        if (ctor) {
            if (n->resolved_decl == NULL) {
                report(ctx, n,
                       "struct constructor CALL has no resolved_decl stamped");
            } else if (n->resolved_decl->kind != VELO_AST_STRUCT_DECL) {
                report(ctx, n,
                       "constructor CALL's resolved_decl does not name a "
                       "STRUCT_DECL");
            }
        } else if (user_task) {
            if (n->resolved_decl == NULL) {
                report(ctx, n,
                       "CALL to a user task has no resolved_decl stamped");
            } else if (n->resolved_decl->kind != VELO_AST_TASK_DECL) {
                report(ctx, n,
                       "CALL's resolved_decl does not name a TASK_DECL");
            }
        } else if (n->resolved_decl != NULL) {
            report(ctx, n,
                   "CALL's resolved_decl is set but this call is neither "
                   "a task-shaped USER_TASK call nor a struct constructor");
        }
        /* `Array[F32](n)`/`Tensor[F32,[2]]()` (aux ==
         * VELO_AST_CALL_BUILTIN_ARRAY_NEW) and a tensor view call like
         * `t.reshape[2,3]()`/`t.slice[1,3]()` are the only two shapes a
         * CALL's callee is ever an INDEX (docs in ast.h:
         * velo_ast_view_recv/_arg, VELO_AST_CALL_BUILTIN_ARRAY_NEW's own
         * doc). The two do NOT behave alike, and treating them alike was a
         * review finding: ARRAY_NEW's bracket is read
         * DIRECTLY -- "the bracket is an INDEX shell the CHECKER decides
         * the meaning of", the dtype name / shape dims never reaching
         * check_expr (confirmed empirically: `Tensor[F32,[2]]()`'s base
         * IDENT, dtype IDENT, and shape LIST + its INT element all lack
         * rtype on a successful check) -- so it stays fully opaque, never
         * walked. A view call's bracket is DIFFERENT: check_tensor_view
         * (typecheck_call.c) explicitly calls check_expr on the receiver AND
         * every bracket argument ("Every node a backend may walk has to
         * carry its type, whether or not the checker needed it" -- its own
         * comment recounts the regression this fixed: `t.slice[1, 2]`
         * declining natively because an unchecked bracket literal carried
         * no rtype), so those DO require rtype -- confirmed
         * empirically with a run-time extent (`t.reshape[m, 2]()`, `m` a
         * local int: velo_ast_view_arg(call, 0) carries a real rtype). Only
         * the INDEX/ATTR shell nodes themselves stay unrequired (never
         * check_expr'd either way). */
        if (n->a != NULL && n->a->kind == VELO_AST_INDEX &&
            n->a->rtype != NULL && n->a->rtype->kind == VELO_LT_FUNC) {
            /* A THIRD INDEX-callee shape, and the one that is no bracket at
             * all: a call through a function VALUE read by subscript
             * (`fs[0](1)`, `d.values()[0](1)`). The checker types the INDEX
             * through check_expr (typecheck_call.c's dynamic-callee arm), so
             * it is an ordinary expression and is walked as one. Taking it
             * for a view (below) walked velo_ast_view_recv -- here the
             * INDEX's base's own callee, a SELECTOR the checker never types
             * (`values` in `values(d)` after the dict-method rewrite) -- and
             * reported a missing rtype the checker never owed: the
             * `--emit-c` abort. */
            wx_push(kids, n->a);
        } else if (n->a != NULL && n->a->kind == VELO_AST_INDEX &&
                   n->aux != (int32_t)VELO_AST_CALL_BUILTIN_ARRAY_NEW) {
            wx_push(kids, velo_ast_view_recv(n));
            /* VELO_TENSOR_MAX_RANK is an over-approximation for every view
             * (reshape's own extent count; slice needs at most 3 --
             * lo/hi/step). velo_ast_view_arg is bounds-checked and returns
             * NULL past the real arity, which walk_expr already no-ops on. */
            for (size_t i = 0; i < VELO_TENSOR_MAX_RANK; i++) {
                wx_push(kids, velo_ast_view_arg(n, i));
            }
        } else if (velo_ast_call_is_from_le_bytes(n)) {
            /* `Array[F32].from_le_bytes(b)`: the callee's bracket is read
             * directly, as ARRAY_NEW's is (the format is the call's own
             * recorded type), so it stays opaque. */
        } else if (n->a != NULL && n->a->kind != VELO_AST_INDEX) {
            wx_push_sel(kids, n->a); /* the callee: a selector */
        }
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arg = n->items.items[i];
            wx_push(kids,
                    arg != NULL && arg->kind == VELO_AST_KWARG ? arg->a : arg);
        }
        return;
    }
    case VELO_AST_IDENT:
        /* Weaker: set only when the name resolves to a bare task VALUE
         * (ast.h's resolved_decl doc, second bullet) -- not re-derivable
         * here without the checker's own shadow-aware symbol table, so only
         * the "non-NULL implies a TASK_DECL" half is checked. */
        if (n->resolved_decl != NULL &&
            n->resolved_decl->kind != VELO_AST_TASK_DECL) {
            report(ctx, n, "IDENT's resolved_decl does not name a TASK_DECL");
        }
        return;
    case VELO_AST_ATTR:
        if (n->aux == VELO_AST_REFLECT_NAME ||
            n->aux == VELO_AST_REFLECT_DESCRIPTION ||
            n->aux == VELO_AST_REFLECT_FLAGS) {
            /* resolved_decl doc, third bullet: stamped on the ATTR's base,
             * not the ATTR itself. */
            if (n->a == NULL || n->a->resolved_decl == NULL) {
                report(ctx, n,
                       "reflection ATTR's base has no resolved_decl stamped");
            } else if (n->a->resolved_decl->kind != VELO_AST_TASK_DECL) {
                report(ctx, n,
                       "reflection ATTR base's resolved_decl does "
                       "not name a TASK_DECL");
            }
            /* The base is a reflection target (the task's own name), not a
             * value read through check_expr -- its rtype is not asserted. */
            return;
        }
        if (n->aux == VELO_AST_ATTR_MODULE_MEMBER ||
            n->aux == VELO_AST_ATTR_ENUM_MEMBER) {
            /* The base names a MODULE or an ENUM, not a value -- check_expr_
             * attr (typecheck_expr.c) resolves it by reading bnode->text/
             * text_len DIRECTLY (module_lookup/enum_lookup), the same
             * selector shape as a CALL's callee, so it is never check_expr'd
             * and never gets rtype (confirmed empirically: `Color.RED if
             * True else Color.BLUE` -- both ATTR nodes stamp fine, their
             * base IDENT 'Color' never does). Nothing further to walk: a
             * dotted-enum base can itself be a nested ATTR (`mod.Enum.
             * MEMBER`), equally unchecked all the way down. */
            if (n->aux == VELO_AST_ATTR_ENUM_MEMBER &&
                (n->resolved_decl == NULL ||
                 n->resolved_decl->kind != VELO_AST_ENUM_DECL)) {
                report(ctx, n,
                       "enum-member ATTR's resolved_decl does not name an "
                       "ENUM_DECL (gitea #578)");
            }
            if (n->aux == VELO_AST_ATTR_MODULE_MEMBER &&
                n->resolved_decl != NULL &&
                n->resolved_decl->kind != VELO_AST_TASK_DECL) {
                report(ctx, n,
                       "module-member ATTR's resolved_decl does not name a "
                       "TASK_DECL");
            }
            return;
        }
        /* An ordinary struct field / method receiver: the base IS a value,
         * checked (and rtype-stamped) via check_expr in the normal way. */
        wx_push(kids, n->a);
        return;
    case VELO_AST_BINARY:
        wx_push(kids, n->a);
        wx_push(kids, n->b);
        return;
    case VELO_AST_CHAIN:
        for (size_t i = 0; i < n->items.count; i++) {
            wx_push(kids, n->items.items[i]);
        }
        return;
    case VELO_AST_UNARY:
    case VELO_AST_AWAIT:
    case VELO_AST_TRYPROP:
    case VELO_AST_LAMBDA: /* body expression; params are untyped IDENTs */
        wx_push(kids, n->a);
        return;
    case VELO_AST_INDEX:
        wx_push(kids, n->a);
        wx_push(kids, n->b);
        for (size_t i = 0; i < n->items.count; i++) {
            wx_push(kids, n->items.items[i]);
        }
        return;
    case VELO_AST_SLICE:
        wx_push(kids, n->a);
        wx_push(kids, n->b);
        wx_push(kids, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            wx_push(kids, n->items.items[i]); /* items[0] = optional step */
        }
        return;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
        for (size_t i = 0; i < n->items.count; i++) {
            wx_push(kids, n->items.items[i]);
        }
        return;
    case VELO_AST_DICT:
        for (size_t i = 0; i < n->items.count; i++) {
            wx_push(kids, n->items.items[i]); /* alternating key, value */
        }
        return;
    case VELO_AST_COMPREHENSION:
        wx_push(kids, n->a); /* element/key expr */
        wx_push(kids, n->b); /* dict value expr, or NULL */
        wx_push(kids, n->c); /* iterable */
        for (size_t i = 0; i < n->items.count; i++) {
            wx_push(kids, n->items.items[i]); /* items[0] = filter cond */
        }
        return;
    case VELO_AST_SPAWN:
        /* typecheck_expr.c's SPAWN arm calls check_call(tc, node->a) DIRECTLY,
         * never check_expr(tc, node->a) -- so the inner CALL itself gets no
         * rtype, though its own callee/args are checked (and walked) the
         * ordinary way inside the CALL case above. */
        wx_push_sel(kids, n->a); /* the call */
        wx_push(kids, n->b);     /* optional `priority <expr>` */
        return;
    case VELO_AST_COND:
        wx_push(kids, n->a);
        wx_push(kids, n->b);
        wx_push(kids, n->c);
        return;
    default:
        return; /* leaf literal: INT/FLOAT/STRING/CHAR/FSTRING/DURATION/
                  BOOL/NONE */
    }
}

/* The expression walk proper: an explicit worklist (velo_ast_walk), so a
 * tree of any depth (a long operator chain) costs no C stack. */
static void
walk_expr_ex(vctx_t *ctx, const velo_ast_node_t *n, bool require_self)
{
    (void)velo_ast_walk(n, require_self ? 1 : 0, walk_expr_node, ctx);
}

static void
walk_expr(vctx_t *ctx, const velo_ast_node_t *n)
{
    walk_expr_ex(ctx, n, true);
}

/* An ASSIGN's target (typecheck_stmt_assign.c's check_assign_target). A WRITE
 * position, not a value read, so the usual rtype requirement does not apply
 * uniformly:
 *
 *   - IDENT: record_node_type is called ONLY when reassigning an EXISTING
 *     binding (`cur != NULL`) -- introducing a brand-new local via a bare
 *     `v = e` (the ASSIGN-shaped twin of an inferred LET) leaves the target
 *     IDENT's rtype permanently NULL, by the checker's own comment at that
 *     site ("An assign target is not otherwise checked as an expression, so
 *     it has no rtype"). Never required here, matching that.
 *   - ATTR: checked via check_expr on the base ONLY, per the same comment's
 *     ATTR contrast -- but the ATTR node ITSELF is also never check_expr'd
 *     (check_assign_target reads target->text/target->a directly, the same
 *     "resolve by hand, do not call check_expr" shape as a CALL's callee),
 *     so this is NOT given the default full walk_expr -- just the base.
 *   - INDEX: record_node_type is called explicitly on every surviving path
 *     (DICT/ARRAY/LIST element-type stores) -- reliably present, so the
 *     INDEX node's own rtype IS required; its base/index sub-expressions are
 *     ordinary check_expr calls, walked normally. */
static void
walk_assign_target(vctx_t *ctx, const velo_ast_node_t *target)
{
    if (target == NULL) {
        return;
    }
    switch (target->kind) {
    case VELO_AST_IDENT:
        return; /* never required; see this function's own doc */
    case VELO_AST_ATTR:
        walk_expr(ctx, target->a); /* the base only, not the ATTR itself */
        return;
    case VELO_AST_INDEX:
        walk_expr(ctx, target->a);
        walk_expr(ctx, target->b);
        for (size_t i = 0; i < target->items.count; i++) {
            walk_expr(ctx, target->items.items[i]);
        }
        if (target->rtype == NULL) {
            report(ctx, target,
                   "INDEX assign target has no rtype after a "
                   "successful recording check");
        }
        return;
    default:
        /* Every other shape is "only simple names can be assigned" -- a
         * compile error, so unreached on a successfully-checked tree. */
        return;
    }
}

/* A match pattern (typecheck_stmt_pattern.c's check_pattern) -- see that
 * function's doc and ast.h's PATTERN kind doc for which sub-slot carries what.
 * A VELO_AST_PAT_REFINE is rewritten to VELO_AST_PAT_CAPTURE in place by
 * check_pattern once checked ("THE FORM IS EXPANDED AWAY HERE, exactly like
 * a meta node"), so no live node is ever observed with that aux -- this
 * walker still accepts it defensively, as the identical case to CAPTURE. */
static void
walk_pattern(vctx_t *ctx, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return;
    }
    switch ((velo_ast_pat_kind_t)pat->aux) {
    case VELO_AST_PAT_WILDCARD:
        return;
    case VELO_AST_PAT_CAPTURE:
    case VELO_AST_PAT_REFINE:
        if (pat->rtype == NULL) {
            report(ctx, pat,
                   "pattern capture has no rtype after a "
                   "successful recording check");
        }
        return;
    case VELO_AST_PAT_LITERAL:
        if (pat->rtype == NULL) {
            report(ctx, pat,
                   "literal pattern has no rtype after a "
                   "successful recording check");
        }
        walk_expr(ctx, pat->a);
        return;
    case VELO_AST_PAT_STRUCT:
        /* stamped alongside the STRUCT pattern's own
         * resolution (typecheck_stmt_pattern.c's VELO_AST_PAT_STRUCT case). */
        if (pat->resolved_decl == NULL) {
            report(ctx, pat, "STRUCT pattern has no resolved_decl stamped");
        } else if (pat->resolved_decl->kind != VELO_AST_STRUCT_DECL) {
            report(ctx, pat,
                   "STRUCT pattern's resolved_decl does not name a "
                   "STRUCT_DECL");
        }
        /* check_pattern records the type the pattern is matched
         * against on a STRUCT pattern too (the resolved-AST contract). */
        if (pat->rtype == NULL) {
            report(ctx, pat,
                   "STRUCT pattern has no rtype after a successful "
                   "recording check");
        }
        for (size_t i = 0; i < pat->items.count; i++) {
            walk_pattern(ctx, pat->items.items[i]);
        }
        /* a variant pattern's binding: a capture, its own rule */
        if (pat->b != NULL && (pat->b->kind != VELO_AST_PATTERN ||
                               pat->b->aux != VELO_AST_PAT_CAPTURE)) {
            report(ctx, pat, "STRUCT pattern's binding is not a capture");
        }
        walk_pattern(ctx, pat->b);
        return;
    case VELO_AST_PAT_OR:
    case VELO_AST_PAT_SEQUENCE:
        for (size_t i = 0; i < pat->items.count; i++) {
            walk_pattern(ctx, pat->items.items[i]);
        }
        return;
    case VELO_AST_PAT_MAPPING:
        /* items alternate key expr, value pattern. */
        for (size_t i = 0; i < pat->items.count; i++) {
            if ((i % 2) == 0) {
                walk_expr(ctx, pat->items.items[i]);
            } else {
                walk_pattern(ctx, pat->items.items[i]);
            }
        }
        return;
    }
}

static void
walk_block(vctx_t *ctx, const velo_ast_node_t *block)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return;
    }
    for (size_t i = 0; i < block->items.count; i++) {
        walk_stmt(ctx, block->items.items[i]);
    }
}

/* A statement, or an IF's else-branch (another IF, a BLOCK, or NULL) -- the
 * same shapes codegen's own "every block context" walkers cover (CLAUDE.md's
 * language-construct checklist), minus the restricted-context allow-lists
 * (Domain / `with <file>`) that are a GATE concern, not a stamp-presence
 * one: every statement shape here is checked identically whichever context
 * it is nested in. */
static void
walk_stmt(vctx_t *ctx, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return;
    }
    switch (n->kind) {
    case VELO_AST_LET:
        walk_expr(ctx, n->b); /* init, or NULL */
        return;
    case VELO_AST_ASSIGN:
        walk_assign_target(ctx, n->a);
        walk_expr(ctx, n->b);
        return;
    case VELO_AST_RETURN:
    case VELO_AST_YIELD:
    case VELO_AST_RAISE:
    case VELO_AST_FAIL:
    case VELO_AST_SLEEP:
    case VELO_AST_EXPR_STMT:
        walk_expr(ctx, n->a);
        return;
    case VELO_AST_FOR:
        walk_expr(ctx, n->b); /* iterable */
        walk_block(ctx, n->c);
        return;
    case VELO_AST_IF:
        walk_expr(ctx, n->a);
        walk_block(ctx, n->b);
        if (n->c != NULL && n->c->kind == VELO_AST_BLOCK) {
            walk_block(ctx, n->c);
        } else {
            walk_stmt(ctx, n->c); /* chained `elif` (another IF), or NULL */
        }
        return;
    case VELO_AST_WHILE:
        walk_expr(ctx, n->a);
        walk_block(ctx, n->b);
        return;
    case VELO_AST_MATCH:
        walk_expr(ctx, n->a);
        for (size_t i = 0; i < n->items.count; i++) {
            walk_stmt(ctx, n->items.items[i]);
        }
        return;
    case VELO_AST_MATCH_CASE:
        walk_pattern(ctx, n->a);
        walk_expr(ctx, n->b); /* guard, or NULL */
        walk_block(ctx, n->c);
        return;
    case VELO_AST_WITH:
    case VELO_AST_TRANSACTION:
        walk_expr(ctx, n->a); /* a Domain's deadline, or the collection */
        if (n->kind == VELO_AST_WITH && velo_ast_with_session(n) != NULL) {
            walk_expr(ctx, velo_ast_with_session(n)->a);
        }
        walk_block(ctx, n->b);
        return;
    case VELO_AST_SELECT:
        for (size_t i = 0; i < n->items.count; i++) {
            walk_stmt(ctx, n->items.items[i]);
        }
        return;
    case VELO_AST_CASE:     /* a=awaited future, b=body */
    case VELO_AST_TIMEOUT:  /* a=duration, b=body */
    case VELO_AST_READABLE: /* a=the Socket/TlsConn name, b=body */
    case VELO_AST_RECV_ARM: /* a=the channel name, b=body */
        walk_expr(ctx, n->a);
        walk_block(ctx, n->b);
        return;
    case VELO_AST_DEFER:
        walk_block(ctx, n->b);
        return;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
    case VELO_AST_PASS:
    case VELO_AST_CANCEL:
        return; /* no child expressions */
    default:
        /* A bare expression used as a statement reaches a BLOCK's items only
         * wrapped in EXPR_STMT, so this covers nothing new in practice; left
         * as a safety net rather than silently skipping an unrecognised
         * shape. */
        walk_expr(ctx, n);
        return;
    }
}

static void
walk_task(vctx_t *ctx, const velo_ast_node_t *task)
{
    if (task == NULL || task->kind != VELO_AST_TASK_DECL) {
        return;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *param = task->items.items[i];
        if (param != NULL && param->kind == VELO_AST_PARAM) {
            walk_expr(ctx, param->b); /* default value, or NULL */
        }
    }
    walk_block(ctx, task->b); /* body, or NULL (a signature/@extern/@native) */
}

static void
walk_methods(vctx_t *ctx, const velo_ast_node_t *methods_block)
{
    if (methods_block == NULL || methods_block->kind != VELO_AST_BLOCK) {
        return;
    }
    for (size_t i = 0; i < methods_block->items.count; i++) {
        walk_task(ctx, methods_block->items.items[i]);
    }
}

static void
walk_decl(vctx_t *ctx, const velo_ast_node_t *d)
{
    if (d == NULL) {
        return;
    }
    switch (d->kind) {
    case VELO_AST_TASK_DECL:
        walk_task(ctx, d);
        return;
    case VELO_AST_STRUCT_DECL:
        for (size_t i = 0; i < d->items.count; i++) {
            const velo_ast_node_t *field = d->items.items[i];
            if (field != NULL && field->kind == VELO_AST_FIELD) {
                walk_expr(ctx, field->b); /* default value, or NULL */
            }
        }
        if (d->a != NULL && d->a->kind == VELO_AST_INVARIANT) {
            walk_expr(ctx, d->a->b); /* predicate over self */
        }
        walk_methods(ctx, d->b);
        return;
    case VELO_AST_PROTOCOL_DECL: /* bodyless signatures; walk_task no-ops */
    case VELO_AST_ENUM_DECL:
        walk_methods(ctx, d->b);
        return;
    case VELO_AST_REFINE_DECL:
        walk_expr(ctx, d->b); /* predicate over self */
        return;
    case VELO_AST_SUM_DECL:
        /* A checker-minted error union (`! A | B`, op KW_ERROR): each
         * variant IDENT carries its error STRUCT_DECL. A
         * hand-written sum's variants are names, not value references. */
        if (d->op == VELO_TOK_KW_ERROR) {
            for (size_t i = 0; i < d->items.count; i++) {
                const velo_ast_node_t *v = d->items.items[i];
                if (v->resolved_decl == NULL ||
                    v->resolved_decl->kind != VELO_AST_STRUCT_DECL) {
                    report(ctx, v,
                           "minted error-sum variant's resolved_decl does "
                           "not name a STRUCT_DECL");
                }
            }
        }
        return;
    /* CONST_DECL
     * (folded away by the checker -- "NO BACKEND EVER SEES A REFERENCE ...
     * which every top-level walk must skip", ast.h's own doc) and IMPORT
     * carry no checked sub-expressions this contract covers. */
    default:
        return;
    }
}

bool
velo_ast_verify_resolved(const velo_ast_node_t *program,
                         velo_ast_verify_result_t *out)
{
    vctx_t ctx = {.out = out, .ok = true};
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return true;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        walk_decl(&ctx, program->items.items[i]);
    }
    return ctx.ok;
}
