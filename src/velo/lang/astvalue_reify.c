/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file astvalue_reify.c
 * @brief The `ast` bridge, reify half: `ast` values -> velo_ast_node_t.
 *
 * Expr / Stmt / Type / Pattern / List reification of a procedural macro's
 * returned values back into AST nodes, the opaque-node clone helpers, the
 * velo_astvalue_reify_* entry points and velo_astvalue_macro_error_msg.
 * Field-index coupling with ast.velo is stated once, in astvalue.c.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/regex.h" /* velo_regex_scan (reify_name_ok) */
#include "velo/lang/ast.h"
#include "velo/lang/astvalue.h"
#include "velo/lang/astvalue_internal.h"
#include "velo/lang/builtin_names.h"
#include "velo/lang/lexer.h"
#include "velo/lang/lexer_rules.h" /* the scanner, the keyword table */
#include "velo/lang/list.h"
#include "velo/lang/mangle_reserved.h" /* VELO_MANGLE_RUNTIME_PREFIX */
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* the field kinds (velo_lang_type_kind_t) */
#include "velo/utils/log.h"

/* ---------------------------------------------------------------------- *
 * REIFY: Expr / Stmt / List[Expr] / List[Stmt] / Type -> velo_ast_node_t.
 * ---------------------------------------------------------------------- */

/* Mints a fresh synthesized node the way typecheck.c's derive_node does:
 * calloc, aux = -1, line/col/mod_id anchored at `at`. */
static velo_ast_node_t *
mint(velo_ast_kind_t kind, const velo_ast_node_t *at)
{
    velo_ast_node_t *n = calloc(1, sizeof(*n));
    if (n != NULL) {
        n->kind = kind;
        n->line = at->line;
        n->col = at->col;
        n->aux = -1;
        n->mod_id = at->mod_id;
    }
    return n;
}

static bool
items_append(velo_ast_list_t *list, velo_ast_node_t *node)
{
    if (list->count == list->cap) {
        size_t newcap = list->cap == 0 ? 2 : list->cap * 2;
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)list->items, newcap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        list->items = grown;
        list->cap = newcap;
    }
    list->items[list->count++] = node;
    return true;
}

static velo_ast_node_t *clone_opaque_node(velo_ast_node_t *owner_program,
                                          const velo_ast_node_t *src);

/* One node of clone_opaque_node, its `a` already cloned as @p a (owned: freed
 * on failure). */
static velo_ast_node_t *
clone_opaque_shell(velo_ast_node_t *owner_program, const velo_ast_node_t *src,
                   velo_ast_node_t *a)
{
    velo_ast_node_t *n = calloc(1, sizeof(*n));
    if (n == NULL) {
        velo_ast_free(a);
        return NULL;
    }
    n->a = a;
    n->kind = src->kind;
    n->line = src->line;
    n->col = src->col;
    n->mod_id = src->mod_id;
    n->op = src->op;
    n->flag = src->flag;
    n->aux = src->aux;
    n->ival = src->ival;
    if (src->text != NULL) {
        n->text = velo_ast_own_text(owner_program, src->text, src->text_len);
        if (n->text == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        n->text_len = src->text_len;
    }
    /* a loop's label and its parallel-for marker / result binding
     * are slots of their own, not among the generic ones above; an Opaque
     * `res: T = parallel for ...` that dropped them reified as a plain loop
     * and left `res` unbound. Every borrowed lexeme is re-owned by the
     * program, like `text`. */
    n->is_parallel = src->is_parallel;
    if (src->label != NULL) {
        n->label = velo_ast_own_text(owner_program, src->label, src->label_len);
        if (n->label == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        n->label_len = src->label_len;
    }
    if (src->result_name != NULL) {
        n->result_name = velo_ast_own_text(owner_program, src->result_name,
                                           src->result_name_len);
        if (n->result_name == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        n->result_name_len = src->result_name_len;
    }
    if (src->result_type != NULL) {
        n->result_type = clone_opaque_node(owner_program, src->result_type);
        if (n->result_type == NULL) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (src->b != NULL) {
        n->b = clone_opaque_node(owner_program, src->b);
        if (n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
    }
    if (src->c != NULL) {
        n->c = clone_opaque_node(owner_program, src->c);
        if (n->c == NULL) {
            velo_ast_free(n);
            return NULL;
        }
    }
    for (size_t i = 0; i < src->items.count; i++) {
        velo_ast_node_t *child =
            clone_opaque_node(owner_program, src->items.items[i]);
        if (child == NULL || !items_append(&n->items, child)) {
            velo_ast_free(child);
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}

/* A faithful (not fresh-minted) clone of an Opaque node's own generic
 * slots -- see astvalue.h's contract: an Opaque value is carried, never
 * fabricated, so it keeps its OWN line/col/mod_id, not `at`'s. Handles only
 * the slots every kind shares (kind/line/col/mod_id/text/op/flag/aux/a/b/c/
 * items) plus a loop's label and parallel-for marker / result binding;
 * checker-written bookkeeping (rtype, derived, ...) is left
 * at its calloc zero, matching "a macro operates on the pre-check shape"
 * (docs/macros-design.md DEC-MACRO-4) -- an Opaque node reached while
 * reflecting a pre-check tree never had that bookkeeping populated either.
 */
static velo_ast_node_t *
clone_opaque_node(velo_ast_node_t *owner_program, const velo_ast_node_t *src)
{
    if (src == NULL) {
        return NULL;
    }
    if (!velo_ast_is_chain(src)) {
        velo_ast_node_t *a = NULL;
        if (src->a != NULL) {
            a = clone_opaque_node(owner_program, src->a);
            if (a == NULL) {
                return NULL;
            }
        }
        return clone_opaque_shell(owner_program, src, a);
    }
    /* A flat operator chain is cloned bottom-up along its spine in a loop,
     * so its length costs no C stack. */
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(src, &spine, &ns)) {
        return NULL;
    }
    velo_ast_node_t *cur = NULL;
    if (spine[ns - 1]->a != NULL) {
        cur = clone_opaque_node(owner_program, spine[ns - 1]->a);
        if (cur == NULL) {
            free((void *)spine);
            return NULL;
        }
    }
    for (size_t i = ns; i-- > 0;) {
        cur = clone_opaque_shell(owner_program, spine[i], cur);
        if (cur == NULL) {
            break;
        }
    }
    free((void *)spine);
    return cur;
}

/** Ceiling on reify_expr/reify_stmt's OWN recursion depth (review-caught: a
 *  macro's fuel budget bounds how much WORK it does building a value, not
 *  how DEEP the value it builds is — a left-leaning `Binary` chain grown one
 *  loop iteration at a time reaches this depth long before fuel would ever
 *  stop it, and reify's C-stack recursion overflows well before that:
 *  measured, depth 60 000 SIGSEGVs).
 *
 *  THE NUMBER IS NOT ABOUT REIFY ALONE. A tree that survives reify is
 *  immediately handed BACK to the ordinary checker (macro_expand_procedural
 *  re-checks the spliced result), which recurses over it with its OWN
 *  ordinary `check_expr` — and THAT recursion has a much lower crash
 *  threshold that is a SEPARATE, PRE-EXISTING bug, not a macro-system one:
 *  a HAND-WRITTEN program with no macro anywhere (`1 + 1 + 1 + …` nested
 *  ~1500 deep) SIGSEGVs the plain Debug checker on its own, and the SAME
 *  shape crashes an ASan build at only ~500-600 (larger stack frames per
 *  recursive call under instrumentation) — measured directly, both via a
 *  hand-written program and via this exact macro path. 200 is chosen with a
 *  real safety margin UNDER the tighter (ASan) measurement, since parity-
 *  asan.sh runs exactly that build: generous for any realistic macro
 *  output, while guaranteeing THIS diagnostic fires before the tree ever
 *  reaches the separate, unfixed recursion limit downstream. (That
 *  downstream limit is real, general, and unrelated to macros — worth its
 *  own fix in the parser/checker; out of scope here, and not something a
 *  bigger number in THIS file could safely paper over.) */
#define VELO_ASTVALUE_REIFY_MAX_DEPTH 200

static velo_ast_node_t *reify_expr_impl(velo_astvalue_ctx_t *ctx,
                                        const velo_astvalue_decls_t *decls,
                                        velo_ast_node_t *owner_program,
                                        const struct velo_lang_struct *value,
                                        const velo_ast_node_t *at);

static velo_ast_node_t *reify_stmt_impl(velo_astvalue_ctx_t *ctx,
                                        const velo_astvalue_decls_t *decls,
                                        velo_ast_node_t *owner_program,
                                        const struct velo_lang_struct *value,
                                        const velo_ast_node_t *at);

static bool reify_source_pos(const velo_ast_node_t *owner_program,
                             const struct velo_lang_list *pos_list,
                             velo_ast_node_t *n);

/* Reads the trailing `pos: List[SourcePos]` field every curated Expr/Stmt
 * member carries as its OWN LAST field (ast.velo) and, when it
 * holds the one element astval_reflect_pos put there, overwrites `n`'s
 * line/col/mod_id with it -- preferring the node's REAL original position over
 * the invocation anchor `mint` already gave it. Left untouched (so `n` keeps
 * the invocation's own position, exactly as before this field existed) when
 * `pos` is empty: a node a macro's own code CONSTRUCTED, with no original
 * anchor to carry. Deliberately generic over WHICH curated kind `value` is
 * -- it reads `pos` by POSITION (the struct's own last field, whatever that
 * index is for this kind) rather than switching on `astval_decl_lookup` the way
 * reify_expr_impl/reify_stmt_impl do, so adding a future curated kind can
 * never forget to call this: every arm already shares ONE call site (below,
 * in reify_expr/reify_stmt), not one per kind. `value` need not be a
 * well-formed curated struct -- reify_expr/reify_stmt call this on every
 * `value` they are handed, including one reify_*_impl already refused
 * (`n == NULL`, a safe no-op) or a value of a kind that has no `pos` field
 * at all (Type/Param/Field/StructDecl/Meta/TaskDecl, never reached via
 * reify_expr/reify_stmt in the first place, so this is purely defensive).
 * ONE exception to "last": `Ident` carries a trailing `bool`
 * `builtin` AFTER `pos`, so a trailing BOOL steps back one field. Ident is the
 * only curated Expr/Stmt kind that ends in a bool. */
static void
reify_apply_pos(const velo_ast_node_t *owner_program,
                const struct velo_lang_struct *value, velo_ast_node_t *n)
{
    if (n == NULL || value == NULL || velo_lang_struct_nfields(value) == 0) {
        return;
    }
    size_t last = velo_lang_struct_nfields(value) - 1;
    if (last > 0 &&
        velo_lang_struct_layout_of(value)->kinds[last] == VELO_LT_BOOL) {
        last--; /* `Ident`: `pos` precedes its trailing `builtin` */
    }
    if (velo_lang_struct_layout_of(value)->kinds[last] != VELO_LT_LIST) {
        return; /* no trailing `pos` (a kind without one: defensive) */
    }
    (void)reify_source_pos(owner_program, astval_fget_list(value, last), n);
}

/* Overwrites @p n's line/col/mod_id with the one `SourcePos` in @p pos_list
 * (a `pos: List[SourcePos]` field's value) and returns true; false, @p n
 * untouched, for an empty list or a position with no real line. The one copy
 * of that reading: reify_apply_pos and velo_astvalue_macro_error_pos. */
static bool
reify_source_pos(const velo_ast_node_t *owner_program,
                 const struct velo_lang_list *pos_list, velo_ast_node_t *n)
{
    if (pos_list == NULL || velo_lang_list_len(pos_list) == 0) {
        return false;
    }
    struct velo_lang_struct *pos_val = astval_list_struct_at(pos_list, 0);
    if (pos_val == NULL || velo_lang_struct_nfields(pos_val) != 3) {
        return false;
    }
    struct velo_lang_string *path = astval_fget_str(pos_val, 0);
    if (path == NULL) {
        return false;
    }
    /* Review follow-up: a macro author can construct a `SourcePos` value BY
     * HAND (nothing stops `SourcePos("", 0, 0)` or a negative `line` from
     * reaching here), unlike astval_reflect_pos's own output, which only ever
     * carries a REAL line (> 0 -- the same "unset" sentinel
     * cg_fault_site_index reads). A `line <= 0` is refused outright rather
     * than cast: 0 would silently erase `mint`'s own invocation anchor
     * (every reader downstream already treats line 0 as "no position
     * recorded"), and a negative value would wrap to a huge `uint32_t`
     * instead of failing cleanly. A non-positive `col` reads as 0 rather
     * than wrapping into a huge column a diagnostic would print. */
    int64_t line = astval_fget_int(pos_val, 1);
    if (line <= 0) {
        return false;
    }
    int64_t col = astval_fget_int(pos_val, 2);
    n->line = (uint32_t)line;
    n->col = col > 0 ? (uint32_t)col : 0;
    n->mod_id = astval_mod_id_from_path(
        owner_program, velo_lang_str_bytes(path), velo_lang_str_len(path));
    return true;
}

/* The depth-guarded entry every reify_expr_impl call site uses BY NAME
 * (reify_expr) — every recursive descent, and reify_expr_list_into's
 * per-element reify, goes through here, never reify_expr_impl directly, so
 * the guard cannot be bypassed by a call site added later without noticing.
 * Refusing (NULL) past VELO_ASTVALUE_REIFY_MAX_DEPTH is the SAME failure
 * shape every reify_* site already handles (a NULL child fails the parent,
 * which fails ITS parent, unwinding cleanly all the way to macro_expand_
 * procedural's existing "could not be reified" diagnostic) — no new error
 * path, just a bound on an existing one. A CYCLIC value (which nothing
 * currently rules out structurally) is the infinite case of the same bug,
 * caught by the same guard: it can never reach a base case, so it recurses
 * until this counts it out. */
/* Forward-declared: its definition sits with the other item-macro REIFY
 * helpers below, but reify_charge and `reify_type`'s `is_func` arm need it
 * first. */
static void reify_err_set(velo_astvalue_ctx_t *ctx, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

/* Count @p n more minted bytes against the ctx's limit (astvalue.h's
 * reify_bytes): false, with reify_err set, past it. */
static bool
reify_charge(velo_astvalue_ctx_t *ctx, size_t n)
{
    ctx->reify_bytes += n;
    if (ctx->reify_limit != 0 && ctx->reify_bytes > ctx->reify_limit) {
        reify_err_set(ctx, "its output passes what is left of the macro memory "
                           "budget: a value that shares a node reifies it at "
                           "each use");
        return false;
    }
    return true;
}

/* mint, its node counted (reify_charge): the one place reify makes a
 * node, so a value shared through any field (an Expr, a Type, a Pattern)
 * pays for each use. */
static velo_ast_node_t *
reify_mint(velo_astvalue_ctx_t *ctx, velo_ast_kind_t kind,
           const velo_ast_node_t *at)
{
    if (!reify_charge(ctx, sizeof(velo_ast_node_t))) {
        return NULL;
    }
    return mint(kind, at);
}

/* velo_ast_own_text, its bytes counted (reify_charge). */
static const char *
reify_own_text(velo_astvalue_ctx_t *ctx, velo_ast_node_t *owner_program,
               const char *bytes, size_t len)
{
    if (!reify_charge(ctx, len + 1)) {
        return NULL;
    }
    return velo_ast_own_text(owner_program, bytes, len);
}

/* The entry check of every recursive reify (Expr, Stmt, Type, Pattern): a
 * refusal already recorded ends the walk (its siblings are never reified,
 * so a shared, too-deep value fails at once instead of once per path), and
 * the depth bound, shared by all four. */
static bool
reify_enter(velo_astvalue_ctx_t *ctx)
{
    if (ctx->reify_err[0] != '\0') {
        return false;
    }
    if (ctx->reify_depth >= VELO_ASTVALUE_REIFY_MAX_DEPTH) {
        VELO_ERROR("astvalue: reify exceeded its recursion depth bound "
                   "(%d) -- the macro's produced value nests too deeply "
                   "(or is cyclic)",
                   VELO_ASTVALUE_REIFY_MAX_DEPTH);
        reify_err_set(ctx, "its value nests deeper than %d (or is cyclic)",
                      VELO_ASTVALUE_REIFY_MAX_DEPTH);
        return false;
    }
    return true;
}

static velo_ast_node_t *
reify_expr(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
           velo_ast_node_t *owner_program, velo_lang_cell_t value,
           const velo_ast_node_t *at)
{
    if (!reify_enter(ctx)) {
        return NULL;
    }
    /* the sum's member struct (None: NULL, refused by the impl) */
    const struct velo_lang_struct *m = astval_sum_struct(value);
    ctx->reify_depth++;
    velo_ast_node_t *n = reify_expr_impl(ctx, decls, owner_program, m, at);
    ctx->reify_depth--;
    reify_apply_pos(owner_program, m, n);
    return n;
}

/* The depth-guarded entry for reify_stmt_impl — same contract as reify_expr,
 * above, and the SAME shared `ctx->reify_depth` counter: a macro's value can
 * nest Expr and Stmt shapes into each other arbitrarily (an `If`'s `cond` is
 * an Expr, an `ExprStmt`'s `value` is an Expr, …), so the bound has to be
 * shared across both kinds of node to mean anything. */
static velo_ast_node_t *
reify_stmt(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
           velo_ast_node_t *owner_program, velo_lang_cell_t value,
           const velo_ast_node_t *at)
{
    if (!reify_enter(ctx)) {
        return NULL;
    }
    /* the sum's member struct (None: NULL, refused by the impl) */
    const struct velo_lang_struct *m = astval_sum_struct(value);
    ctx->reify_depth++;
    velo_ast_node_t *n = reify_stmt_impl(ctx, decls, owner_program, m, at);
    ctx->reify_depth--;
    reify_apply_pos(owner_program, m, n);
    return n;
}

/* The shared Opaque case (identical for Expr and Stmt: the decl alone
 * decides it, never the caller's expectation). Returns NULL (a hard
 * failure, not "reflects to nothing") when the handle cannot be resolved --
 * a handle from a different ctx, or out of range, means the caller mixed up
 * two marshalling sessions, which must never silently produce garbage. */
static velo_ast_visit_t
count_node_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)node;
    ++*(size_t *)ctx;
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_node_t *
reify_opaque(velo_astvalue_ctx_t *ctx, velo_ast_node_t *owner_program,
             const struct velo_lang_struct *value)
{
    int64_t handle = astval_fget_int(value, 0);
    const velo_ast_node_t *src = astval_opaque_resolve(ctx, handle);
    if (src == NULL) {
        VELO_ERROR("astvalue: Opaque handle %lld does not resolve in this "
                   "reify session",
                   (long long)handle);
        return NULL;
    }
    velo_ast_node_t *n = clone_opaque_node(owner_program, src);
    if (n == NULL) {
        return NULL;
    }
    size_t nodes = 0;
    (void)velo_ast_visit(n, count_node_visit, &nodes);
    if (!reify_charge(ctx, nodes * sizeof(velo_ast_node_t))) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

static bool
str_field_bytes(const struct velo_lang_struct *value, size_t i,
                const char **bytes, size_t *len)
{
    struct velo_lang_string *s = astval_fget_str(value, i);
    if (s == NULL) {
        return false;
    }
    *bytes = velo_lang_str_bytes(s);
    *len = velo_lang_str_len(s);
    return true;
}

/* What a minted name may be beyond one plain identifier (reify_name_ok). */
enum {
    REIFY_NAME_PLAIN = 0,
    REIFY_NAME_DOTTED = 1u << 0,  /* a module path, `pkg.mod` */
    REIFY_NAME_NONE = 1u << 1,    /* the type `None` (parse_type) */
    REIFY_NAME_ERROR = 1u << 2,   /* `error` after `.`/`task` (expect_name) */
    REIFY_NAME_TIMEOUT = 1u << 3, /* `timeout=` (parse_call_arg) */
    /* A bare type-bracket extent (`Array[F32, 4]`'s `4`), which reflect_type
     * writes as a Type's name. */
    REIFY_NAME_INT = 1u << 4,
    /* The compiler's joint (`___`), only in a slot the parser's desugars and
     * the checker mint into and an item macro hands back (a local, a loop
     * variable, a reference, an attribute, a type, a pattern, a loop label,
     * a With's name: `ack___I___tail`, `p___I___0`). In a task's
     * or parameter's name it would forge a mangled C name. */
    REIFY_NAME_JOINT = 1u << 5,
};

/* Defined with reify_literal_lexeme_ok, its twin for literals. */
static bool reify_name_ok(velo_astvalue_ctx_t *ctx, const char *what,
                          const char *bytes, size_t len, unsigned allow);

/* Fills `items` by walking a `List[Expr]` value, reifying each element in
 * order. Returns false on a non-list value or the first reify failure. */
static bool
reify_expr_list_into(velo_astvalue_ctx_t *ctx,
                     const velo_astvalue_decls_t *decls,
                     velo_ast_node_t *owner_program,
                     const struct velo_lang_list *list,
                     const velo_ast_node_t *at, velo_ast_list_t *items)
{
    if (list == NULL) {
        return false;
    }
    const struct velo_lang_list *l = list;
    for (size_t i = 0; i < velo_lang_list_len(l); i++) {
        velo_ast_node_t *elem = reify_expr(ctx, decls, owner_program,
                                           velo_lang_list_get_cell(l, i), at);
        if (elem == NULL || !items_append(items, elem)) {
            velo_ast_free(elem);
            return false;
        }
    }
    return true;
}

/* The `Stmt` twin of reify_expr_list_into -- walks a `List[Stmt]`. */
static bool
reify_stmt_list_into(velo_astvalue_ctx_t *ctx,
                     const velo_astvalue_decls_t *decls,
                     velo_ast_node_t *owner_program,
                     const struct velo_lang_list *list,
                     const velo_ast_node_t *at, velo_ast_list_t *items)
{
    if (list == NULL) {
        return false;
    }
    const struct velo_lang_list *l = list;
    for (size_t i = 0; i < velo_lang_list_len(l); i++) {
        velo_ast_node_t *elem = reify_stmt(ctx, decls, owner_program,
                                           velo_lang_list_get_cell(l, i), at);
        if (elem == NULL || !items_append(items, elem)) {
            velo_ast_free(elem);
            return false;
        }
    }
    return true;
}

/* Appends one minted VELO_AST_KWARG node per `List[KwArg]` element
 * (text=name, a=reified value) onto an EXISTING items list -- used by
 * CALL's `kwargs` and META's `kwargs`, both
 * of which append AFTER their own positional elements, mirroring the
 * parser's own "positional, then VELO_AST_KWARG" item order (ast.h). */
static bool
reify_kwarg_list_into(velo_astvalue_ctx_t *ctx,
                      const velo_astvalue_decls_t *decls,
                      velo_ast_node_t *owner_program,
                      const struct velo_lang_list *list,
                      const velo_ast_node_t *at, velo_ast_list_t *items)
{
    if (list == NULL) {
        return false;
    }
    const struct velo_lang_list *l = list;
    for (size_t i = 0; i < velo_lang_list_len(l); i++) {
        const struct velo_lang_struct *elem = astval_list_struct_at(l, i);
        if (elem == NULL ||
            astval_decl_lookup(decls, velo_lang_struct_decl(elem)) !=
                VELO_ASTVAL_KWARG) {
            return false;
        }
        const char *kwname;
        size_t kwname_len;
        if (!str_field_bytes(elem, 0, &kwname, &kwname_len) ||
            !reify_name_ok(ctx, "a KwArg's", kwname, kwname_len,
                           REIFY_NAME_TIMEOUT)) {
            return false;
        }
        velo_ast_node_t *kw = reify_mint(ctx, VELO_AST_KWARG, at);
        if (kw == NULL) {
            return false;
        }
        kw->text = reify_own_text(ctx, owner_program, kwname, kwname_len);
        if (kw->text == NULL) {
            velo_ast_free(kw);
            return false;
        }
        kw->text_len = kwname_len;
        kw->a =
            reify_expr(ctx, decls, owner_program, astval_fget_sum(elem, 1), at);
        if (kw->a == NULL || !items_append(items, kw)) {
            velo_ast_free(kw);
            return false;
        }
    }
    return true;
}

/* Fills `metas` by walking a `List[Meta]` value, minting one VELO_AST_META
 * (decorator form, flag=false -- a task's own metas list never holds the
 * invocation form, see ast.velo's own Meta doc) per element, with `items`
 * rebuilt as `args` followed by `kwargs` (reify_expr_list_into then
 * reify_kwarg_list_into, the same split reify_expr_impl's own CALL case
 * uses). */
static bool
reify_meta_list_into(velo_astvalue_ctx_t *ctx,
                     const velo_astvalue_decls_t *decls,
                     velo_ast_node_t *owner_program,
                     const struct velo_lang_list *list,
                     const velo_ast_node_t *at, velo_ast_list_t *metas)
{
    if (list == NULL) {
        return false;
    }
    const struct velo_lang_list *l = list;
    for (size_t i = 0; i < velo_lang_list_len(l); i++) {
        const struct velo_lang_struct *elem = astval_list_struct_at(l, i);
        if (elem == NULL ||
            astval_decl_lookup(decls, velo_lang_struct_decl(elem)) !=
                VELO_ASTVAL_META) {
            return false;
        }
        const char *mname;
        size_t mname_len;
        if (!str_field_bytes(elem, 0, &mname, &mname_len) ||
            !reify_name_ok(ctx, "a Meta's", mname, mname_len,
                           REIFY_NAME_PLAIN)) {
            return false;
        }
        velo_ast_node_t *m = reify_mint(ctx, VELO_AST_META, at);
        if (m == NULL) {
            return false;
        }
        m->text = reify_own_text(ctx, owner_program, mname, mname_len);
        if (m->text == NULL) {
            velo_ast_free(m);
            return false;
        }
        m->text_len = mname_len;
        m->flag = false;
        if (!reify_expr_list_into(ctx, decls, owner_program,
                                  astval_fget_list(elem, 1), at, &m->items) ||
            !reify_kwarg_list_into(ctx, decls, owner_program,
                                   astval_fget_list(elem, 2), at, &m->items)) {
            velo_ast_free(m);
            return false;
        }
        if (!items_append(metas, m)) {
            velo_ast_free(m);
            return false;
        }
    }
    return true;
}

/* `ctx`/`decls` are threaded through solely to reify a
 * non-empty `extents` (each element an ordinary `Expr`, reified via
 * reify_expr exactly like any other Expr field) -- `Type` itself still has
 * no Opaque member, so neither is otherwise needed here.
 *
 * `extents`'s presence is what decides the SHAPE reify produces, mirroring
 * reflect_type's own classification exactly: non-empty `extents` means the
 * source was a bracketed `[...]` shape list (`Tensor[F32, [2, 3]]`), so
 * they are re-wrapped in a freshly minted VELO_AST_LIST appended AFTER
 * `args`' own reified items -- the same item order `parse_type` itself
 * produces (dtype, then shape). An empty `extents` reifies exactly as
 * before this field existed: no third bracket item at all, so a `Type`
 * built by macro code compiled against the OLD two-field shape (where
 * `extents` defaults to `[]`) is unaffected.
 *
 * `errors`'s presence (field 3) decides a DIFFERENT axis: a
 * non-empty one means the whole value describes a VELO_AST_ERRUNION_TYPE
 * (`T ! E1 | E2`), not a plain VELO_AST_TYPE, so the ordinary TYPE node
 * built from name/args/extents is wrapped rather than returned -- see the
 * end of this function. */
/* A literal node's text is the SOURCE LEXEME (quotes, escapes, suffix and all):
 * every backend decodes it by position, so `Str("abc")` (no quotes) printed
 * `b`, `Str("")` crashed the checker and `Bytes("abc")` ran out of memory. The
 * parser never produces such a node, because the lexer rejects it first --
 * but a procedural macro builds the node from a bare string, bypassing the
 * lexer. Re-lex the text with the REAL lexer and require exactly
 * one token of the node's own kind that spans all of it: one copy of the
 * rule, the lexer's (char = one code point, string escapes, bytes ASCII body,
 * number and duration forms). Reports through ctx->reify_err and returns
 * false when the text is not one well-formed literal of that kind. */
static bool
reify_literal_lexeme_ok(velo_astvalue_ctx_t *ctx, velo_astvalue_kind_t k,
                        const char *bytes, size_t len)
{
    velo_token_kind_t want = VELO_TOK_DURATION;
    const char *what = "a duration";
    switch (k) {
    case VELO_ASTVAL_INT:
        want = VELO_TOK_INT;
        what = "an integer";
        break;
    case VELO_ASTVAL_FLOAT:
        want = VELO_TOK_FLOAT;
        what = "a float";
        break;
    case VELO_ASTVAL_STR:
        want = VELO_TOK_STRING;
        what = "a string";
        break;
    case VELO_ASTVAL_CHAR:
        want = VELO_TOK_CHAR;
        what = "a char";
        break;
    case VELO_ASTVAL_BYTES:
        want = VELO_TOK_BYTES;
        what = "a bytes";
        break;
    default:
        break; /* only reached for DURATION, the initial value */
    }
    bool ok = false;
    /* The lexer's own refusal (an unknown escape, an unterminated literal),
     * kept so the diagnostic names WHY the text is not one lexeme (gitea
     * `Str("\"a\\qb\"")` is refused by the lexer's escape rule, the
     * same one a source literal meets). */
    char lexwhy[VELO_LEXER_ERROR_MAX] = "";
    if (len > 0) {
        velo_token_list_t toks;
        /* An integer's or float's text may carry one leading sign
         * (`Int(str(0 - 3))`, `Float("-2.5")`): the lexer reads it as MINUS +
         * number, but the checker accepts a signed text
         * (velo_lang_parse_int_literal / velo_lang_float_shape_ok),
         * so lex the digits. */
        if ((k == VELO_ASTVAL_INT || k == VELO_ASTVAL_FLOAT) && len > 1 &&
            bytes[0] == '-') {
            bytes++;
            len--;
        }
        (void)velo_lexer_run(bytes, len, &toks);
        if (toks.error != VELO_SUCCESS) {
            (void)snprintf(lexwhy, sizeof lexwhy, "%s", toks.error_msg);
        }
        ok = toks.error == VELO_SUCCESS && toks.count >= 2 &&
             (toks.tokens[0].kind == want ||
              (k == VELO_ASTVAL_STR &&
               toks.tokens[0].kind == VELO_TOK_RSTRING) ||
              (k == VELO_ASTVAL_INT && toks.tokens[0].kind == VELO_TOK_SIZE)) &&
             toks.tokens[0].lexeme != NULL && toks.tokens[0].length == len;
        for (size_t i = 1; ok && i < toks.count; i++) {
            ok = toks.tokens[i].kind == VELO_TOK_NEWLINE ||
                 toks.tokens[i].kind == VELO_TOK_EOF;
        }
        velo_token_list_destroy(&toks);
    }
    /* The two literal rules the PARSER adds on top of the lexer
     * (parse_primary): a char is exactly one code point, a bytes body is ASCII
     * with the fixed escape set. The same two validators, not a restatement. */
    if (ok && k == VELO_ASTVAL_CHAR) {
        int64_t cp;
        ok = velo_lang_parse_char_literal(bytes, len, &cp);
    }
    if (ok && k == VELO_ASTVAL_BYTES) {
        char *decoded = NULL;
        size_t dlen = 0;
        const char *why = NULL;
        ok = velo_lang_bytes_unescape(bytes, len, &decoded, &dlen, &why);
        free(decoded);
    }
    if (!ok) {
        reify_err_set(ctx,
                      "%s literal's text is not one source lexeme (got "
                      "'%.*s')%s%s",
                      what, (int)(len > 24 ? 24 : len), bytes,
                      lexwhy[0] != '\0' ? ": " : "", lexwhy);
    }
    return ok;
}

/* Writes at most 24 bytes of @p bytes into @p out (@p cap bytes) for a
 * diagnostic, a control byte as '?', so a refused name cannot spill a newline
 * or a terminal escape into the message. */
static void
reify_name_quote(char *out, size_t cap, const char *bytes, size_t len)
{
    size_t n = len > 24 ? 24 : len;
    if (n >= cap) {
        n = cap - 1;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)bytes[i];
        out[i] = (char)(c < 0x20 || c == 0x7f ? '?' : c);
    }
    out[n] = '\0';
}

/* A NAME a macro mints (a task, parameter, local, loop variable, keyword,
 * attribute, label, type, pattern or `@` name) reaches both backends as an
 * identifier, and the C backend writes it into the emitted C as one: text
 * that is not one would be pasted into the program verbatim. The parser only
 * ever stores an identifier lexeme there; a procedural macro builds the node
 * from a bare string. So, as reify_literal_lexeme_ok does for a literal,
 * scan the text with the LEXER's own token rules (velo_lexer_scanner, the
 * keyword table) and require one IDENT spanning all of it, or a dotted run of
 * them where @p allow says so: no space, no punctuation, and a keyword lexes
 * as its own kind and is refused. A name in the runtime's C namespace
 * (`velo__x`) is refused as the lexer refuses it, and so is one holding the
 * compiler's joint (`___`) unless @p allow has REIFY_NAME_JOINT: the parser's
 * own desugars mint such names (`unpack___I___0`), and an item macro hands
 * them back unchanged.
 * @p what names the slot for the diagnostic. */
static bool
reify_name_ok(velo_astvalue_ctx_t *ctx, const char *what, const char *bytes,
              size_t len, unsigned allow)
{
    velo_error_code_t rc = VELO_SUCCESS;
    const velo_regex_scanner_t *scanner = velo_lexer_scanner(&rc);
    bool ok = scanner != NULL && bytes != NULL && len > 0;
    bool runtime = false;
    bool joint = false;
    size_t off = 0;
    while (ok) {
        velo_regex_token_t tok;
        ok = velo_regex_scan(scanner, bytes, len, off, &tok) == VELO_SUCCESS &&
             tok.matched && tok.length > 0;
        if (!ok) {
            break;
        }
        velo_token_kind_t kind = (velo_token_kind_t)tok.token;
        if (kind == VELO_TOK_IDENT) {
            runtime = velo_mangle_has_runtime_prefix(bytes + off,
                                                     (uint32_t)tok.length);
            joint = (allow & REIFY_NAME_JOINT) == 0 &&
                    velo_mangle_contains_sep(bytes + off, (uint32_t)tok.length);
            kind = velo_lexer_keyword_kind(bytes + off, (uint32_t)tok.length);
        }
        ok = !runtime && !joint &&
             (kind == VELO_TOK_IDENT ||
              ((allow & REIFY_NAME_NONE) != 0 && kind == VELO_TOK_KW_NONE) ||
              ((allow & REIFY_NAME_ERROR) != 0 && kind == VELO_TOK_KW_ERROR) ||
              ((allow & REIFY_NAME_TIMEOUT) != 0 &&
               kind == VELO_TOK_KW_TIMEOUT) ||
              ((allow & REIFY_NAME_INT) != 0 && kind == VELO_TOK_INT));
        off += tok.length;
        if (!ok || (allow & REIFY_NAME_DOTTED) == 0 || off >= len ||
            bytes[off] != '.') {
            break;
        }
        off++; /* the dot: another segment must follow */
    }
    ok = ok && off == len;
    if (!ok) {
        char shown[32];
        reify_name_quote(shown, sizeof shown, bytes != NULL ? bytes : "",
                         bytes != NULL ? len : 0);
        reify_err_set(ctx, "%s name '%s' is not one identifier%s", what, shown,
                      runtime ? " (the prefix " VELO_MANGLE_RUNTIME_PREFIX
                                " is the runtime's own namespace)"
                      : joint ? " (" VELO_MANGLE_SEP " is the compiler's own "
                                "joint)"
                              : "");
    }
    return ok;
}

static velo_ast_node_t *reify_type_impl(velo_astvalue_ctx_t *ctx,
                                        const velo_astvalue_decls_t *decls,
                                        velo_ast_node_t *owner_program,
                                        const struct velo_lang_struct *value,
                                        const velo_ast_node_t *at);

/* reify_type_impl behind reify_enter: a Type or Pattern value can share a node
 * and nest as an Expr can, so it takes the same entry check and depth. */
static velo_ast_node_t *
reify_type(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
           velo_ast_node_t *owner_program, const struct velo_lang_struct *value,
           const velo_ast_node_t *at)
{
    if (!reify_enter(ctx)) {
        return NULL;
    }
    ctx->reify_depth++;
    velo_ast_node_t *n = reify_type_impl(ctx, decls, owner_program, value, at);
    ctx->reify_depth--;
    return n;
}

static velo_ast_node_t *
reify_type_impl(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                velo_ast_node_t *owner_program,
                const struct velo_lang_struct *value, const velo_ast_node_t *at)
{
    if (value == NULL) {
        return NULL;
    }
    const char *name;
    size_t name_len;
    if (!str_field_bytes(value, 0, &name, &name_len)) {
        return NULL;
    }
    if (name_len > 0 && !reify_name_ok(ctx, "a Type's", name, name_len,
                                       REIFY_NAME_DOTTED | REIFY_NAME_NONE |
                                           REIFY_NAME_INT | REIFY_NAME_JOINT)) {
        return NULL;
    }
    velo_ast_node_t *n = reify_mint(ctx, VELO_AST_TYPE, at);
    if (n == NULL) {
        return NULL;
    }
    if (name_len > 0) {
        n->text = reify_own_text(ctx, owner_program, name, name_len);
        if (n->text == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        n->text_len = name_len;
    }
    struct velo_lang_list *args = astval_fget_list(value, 1);
    if (args != NULL) {
        for (size_t i = 0; i < velo_lang_list_len(args); i++) {
            velo_ast_node_t *arg = reify_type(
                ctx, decls, owner_program, astval_list_struct_at(args, i), at);
            if (arg == NULL || !items_append(&n->items, arg)) {
                velo_ast_free(arg);
                velo_ast_free(n);
                return NULL;
            }
        }
    }
    /* `is_func`, field 5: `args` (just reified into `n->items`
     * above) are a FUNCTION TYPE's parameter types, not generic arguments --
     * convert `n` from TYPE to FUNC_TYPE (clearing the name, which `is_func`
     * never sets) and reify `func_ret`'s single element as its return type.
     * Does NOT return here: a fallible function-typed return (`-> (int) ->
     * int ! E`) is `is_func=True` WITH a non-empty `errors` on the SAME
     * value (reflect_type's ERRUNION arm writes `errors` onto whatever
     * `reflect_type(node->a)` already produced, is_func included) -- falling
     * through to the `errors` wrap below, past the `qualifier` step a
     * function type never has (review-caught, an earlier cut
     * returned immediately here, silently dropping `errors` on exactly this
     * combination). Refused (not a silently return-type-less FUNC_TYPE) when
     * `func_ret` is empty -- a function type always has exactly one. */
    bool is_func = astval_fget_bool(value, 5);
    if (is_func) {
        n->kind = VELO_AST_FUNC_TYPE;
        n->text = NULL;
        n->text_len = 0;
        struct velo_lang_list *func_ret = astval_fget_list(value, 6);
        if (func_ret == NULL || velo_lang_list_len(func_ret) != 1) {
            reify_err_set(ctx, "Type: is_func=True needs exactly one "
                               "func_ret element (the return type)");
            velo_ast_free(n);
            return NULL;
        }
        n->a = reify_type(ctx, decls, owner_program,
                          astval_list_struct_at(func_ret, 0), at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
    } else {
        /* `is_shared`, field 7: the `shared` qualifier (DEC-68-24), the TYPE
         * node's flag; a function type never takes one. */
        n->flag = astval_fget_bool(value, 7);
        /* `qualifier`, field 4: a non-empty single-element
         * list means a dotted `module.Name` -- reify it and assign to `n`'s
         * own `a` (parser.c's own comment: "Store the module qualifier as a
         * child TYPE node in `a`"), BEFORE any `errors` wrapping below, so a
         * fallible, qualified return type (`-> pq.Conn ! E`) carries both.
         * Skipped for `is_func`, which already used `n->a` for its return
         * type above and never has a qualifier of its own. */
        struct velo_lang_list *qualifier = astval_fget_list(value, 4);
        if (qualifier != NULL && velo_lang_list_len(qualifier) > 0) {
            n->a = reify_type(ctx, decls, owner_program,
                              astval_list_struct_at(qualifier, 0), at);
            if (n->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
    }
    struct velo_lang_list *extents = astval_fget_list(value, 2);
    if (extents != NULL && velo_lang_list_len(extents) > 0) {
        velo_ast_node_t *shape = reify_mint(ctx, VELO_AST_LIST, at);
        if (shape == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        for (size_t i = 0; i < velo_lang_list_len(extents); i++) {
            velo_ast_node_t *e =
                reify_expr(ctx, decls, owner_program,
                           velo_lang_list_get_cell(extents, i), at);
            if (e == NULL || !items_append(&shape->items, e)) {
                velo_ast_free(e);
                velo_ast_free(shape);
                velo_ast_free(n);
                return NULL;
            }
        }
        if (!items_append(&n->items, shape)) {
            velo_ast_free(shape);
            velo_ast_free(n);
            return NULL;
        }
    }
    /* `nullable`, field 8: the source was `T | None`, which wraps the held
     * type before any `errors` wrap (`-> T | None ! E`). */
    if (astval_fget_bool(value, 8)) {
        if (is_func) {
            reify_err_set(ctx, "Type: an optional function type "
                               "(is_func=True with nullable=True) is not "
                               "supported");
            velo_ast_free(n);
            return NULL;
        }
        velo_ast_node_t *opt = reify_mint(ctx, VELO_AST_OPTIONAL_TYPE, at);
        if (opt == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        opt->a = n;
        n = opt;
    }
    /* `errors`, field 3: a non-empty list means the SOURCE
     * annotation was a VELO_AST_ERRUNION_TYPE (`T ! E1 | E2`), not a plain
     * VELO_AST_TYPE -- `n` built above is exactly that fallible annotation's
     * own ok-type `a`, so it is wrapped rather than returned, mirroring
     * reflect_type's own ERRUNION_TYPE arm exactly. */
    struct velo_lang_list *errors = astval_fget_list(value, 3);
    if (errors != NULL && velo_lang_list_len(errors) > 0) {
        velo_ast_node_t *eu = reify_mint(ctx, VELO_AST_ERRUNION_TYPE, at);
        if (eu == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        eu->a = n;
        for (size_t i = 0; i < velo_lang_list_len(errors); i++) {
            velo_ast_node_t *e =
                reify_type(ctx, decls, owner_program,
                           astval_list_struct_at(errors, i), at);
            if (e == NULL || !items_append(&eu->items, e)) {
                velo_ast_free(e);
                velo_ast_free(eu);
                return NULL;
            }
        }
        return eu;
    }
    return n;
}

/* ---------------------------------------------------------------------- *
 * Item-macro (macro system S4, docs/macros-design.md DEC-MACRO-6; widened per
 * docs/tensor-macro-design.md DEC-TM-7) REIFY:
 * List[Param] / TaskDecl / List[TaskDecl] -> velo_ast_node_t (VELO_AST_PARAM
 * / VELO_AST_TASK_DECL). This is an item macro's OUTPUT direction; see
 * reflect_param_list_from / velo_astvalue_reflect_taskdecl above for the
 * (as of TM-S3) separate REFLECT direction -- a task-decorating macro's
 * INPUT, the decorated task itself, never the macro's own returned value.
 * ---------------------------------------------------------------------- */

/* Set @p ctx's reify_err, FIRST-WINS (never overwrites an already-set
 * message -- see the field's own doc in astvalue.h for why). Truncates
 * silently on a message longer than the buffer, same posture as every other
 * fixed-size diagnostic buffer in this compiler (macro_error_msg_budget's
 * sibling). Declared above, by reify_type's own comment -- this is just the
 * definition. */
static void
reify_err_set(velo_astvalue_ctx_t *ctx, const char *fmt, ...)
{
    if (ctx == NULL || ctx->reify_err[0] != '\0') {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ctx->reify_err, sizeof(ctx->reify_err), fmt, ap);
    va_end(ap);
}

/* Fills `items` by walking a `List[Param]` value, reifying each element into
 * a VELO_AST_PARAM node -- mirrors reify_expr_list_into's shape exactly (a
 * plain, non-sum-tagged element, the same way reify_field_list_into would if
 * Field ever needed a reify direction). `mint` leaves `aux = -1`, which is
 * the WRONG sentinel for a PARAM (`aux` there means velo_ast_param_kind_t,
 * not "no call resolution"), so it is overwritten explicitly rather than
 * left at mint's default. `p->flag` (parse_param's own "flag = mutable")
 * comes from the struct's field 2, `mutable` -- an additive
 * field (ast.velo's own doc); a `Param` built by macro code compiled against
 * an OLDER, narrower shape still supplies every trailing field, defaulted by
 * the struct's own field defaults, so every read below is always
 * well-formed.
 *
 * Field 7, `positional_only`, must be a prefix of the list (the parser's `/`
 * marks each of them with `op = VELO_TOK_SLASH`).
 *
 * Fields 3/4/5: `keyword_only` is CHEAP to
 * reify (just a flag -- `p->op = VELO_TOK_STAR`, `parse_fn_tail`'s own
 * marking, mirrored exactly); `has_default`/`is_vararg` are each REFUSED
 * when true (ast.velo's own Param doc has the full argument -- no default
 * VALUE was ever captured to reify an initializer from, and folding
 * `*args`/`**kwargs` into one bool loses which collector to mint). Field 6,
 * `has_type`: gates whether `type_ann` (field 1) is reified
 * at all -- `False` (a `self`/enum-method-receiver parameter, legal and
 * common) leaves `p->a = NULL` exactly as a hand-parsed one's would, never
 * refused. Refused
 * via `ctx->reify_err`, a SPECIFIC diagnostic the caller can report instead
 * of the generic "could not be reified" catch-all, naming the field and the
 * parameter -- never a silently dropped or wrong parameter. */
static bool
reify_param_list_into(velo_astvalue_ctx_t *ctx,
                      const velo_astvalue_decls_t *decls,
                      velo_ast_node_t *owner_program,
                      const struct velo_lang_list *list,
                      const velo_ast_node_t *at, velo_ast_list_t *items)
{
    if (list == NULL) {
        return false;
    }
    const struct velo_lang_list *l = list;
    bool posonly_open = true; /* positional_only must be a prefix */
    for (size_t i = 0; i < velo_lang_list_len(l); i++) {
        const struct velo_lang_struct *elem = astval_list_struct_at(l, i);
        if (elem == NULL ||
            astval_decl_lookup(decls, velo_lang_struct_decl(elem)) !=
                VELO_ASTVAL_PARAM) {
            return false;
        }
        const char *pname;
        size_t pname_len;
        if (!str_field_bytes(elem, 0, &pname, &pname_len) ||
            !reify_name_ok(ctx, "a Param's", pname, pname_len,
                           REIFY_NAME_PLAIN)) {
            return false;
        }
        if (astval_fget_bool(elem, 4)) {
            reify_err_set(ctx,
                          "Param '%.*s' has has_default=True, but no default "
                          "value is captured to reify -- construct it with "
                          "has_default=False (the default) or raise a "
                          "MacroError instead",
                          (int)pname_len, pname);
            return false;
        }
        if (astval_fget_bool(elem, 5)) {
            reify_err_set(ctx,
                          "Param '%.*s' has is_vararg=True, but reification "
                          "cannot tell '*args' from '**kwargs' -- construct "
                          "it with is_vararg=False (the default) or raise a "
                          "MacroError instead",
                          (int)pname_len, pname);
            return false;
        }
        const bool posonly = astval_fget_bool(elem, 7);
        if (posonly && (!posonly_open || astval_fget_bool(elem, 3))) {
            reify_err_set(ctx,
                          "Param '%.*s' has positional_only=True, but only "
                          "the leading parameters can be positional-only "
                          "and none of them keyword_only",
                          (int)pname_len, pname);
            return false;
        }
        posonly_open = posonly_open && posonly;
        velo_ast_node_t *p = reify_mint(ctx, VELO_AST_PARAM, at);
        if (p == NULL) {
            return false;
        }
        p->aux = VELO_AST_PARAM_NORMAL;
        p->text = reify_own_text(ctx, owner_program, pname, pname_len);
        if (p->text == NULL) {
            velo_ast_free(p);
            return false;
        }
        p->text_len = pname_len;
        /* `has_type`, field 6: a `self`/enum-method-receiver
         * parameter is legitimately unannotated (ast.velo's own doc) --
         * `p->a` stays NULL exactly as a hand-parsed one's would, rather
         * than minting a spurious empty-named Type node for it. */
        if (astval_fget_bool(elem, 6)) {
            p->a = reify_type(ctx, decls, owner_program,
                              astval_fget_struct(elem, 1), at);
            if (p->a == NULL) {
                velo_ast_free(p);
                return false;
            }
        }
        p->flag = astval_fget_bool(elem, 2);
        if (astval_fget_bool(elem, 3)) {
            p->op = VELO_TOK_STAR; /* keyword-only, parse_fn_tail's marking */
        } else if (posonly) {
            p->op = VELO_TOK_SLASH; /* positional-only, likewise */
        }
        if (!items_append(items, p)) {
            velo_ast_free(p);
            return false;
        }
    }
    return true;
}

/* `type_params`, field 10: a generic task's `[T, U]` minted as the parser
 * does (parse_type_params: a BLOCK of IDENTs on @p n's `c`); an empty list
 * leaves the task plain. An empty name is refused, as a task's is. */
static bool
reify_type_params(velo_astvalue_ctx_t *ctx, velo_ast_node_t *owner_program,
                  const struct velo_lang_list *l, const velo_ast_node_t *at,
                  velo_ast_node_t *n)
{
    size_t count = l != NULL ? velo_lang_list_len(l) : 0;
    if (count == 0) {
        return l != NULL;
    }
    velo_ast_node_t *tp = reify_mint(ctx, VELO_AST_BLOCK, at);
    if (tp == NULL) {
        return false;
    }
    n->c = tp;
    for (size_t i = 0; i < count; i++) {
        struct velo_lang_string *s = velo_lang_list_get(l, i).as.str;
        const char *bytes = s != NULL ? velo_lang_str_bytes(s) : NULL;
        size_t len = s != NULL ? velo_lang_str_len(s) : 0;
        if (len == 0) {
            reify_err_set(ctx, "TaskDecl '%.*s': type parameter %zu is empty",
                          (int)n->text_len, n->text, i + 1);
            return false;
        }
        if (!reify_name_ok(ctx, "a type parameter's", bytes, len,
                           REIFY_NAME_PLAIN)) {
            return false;
        }
        velo_ast_node_t *id = reify_mint(ctx, VELO_AST_IDENT, at);
        if (id == NULL || !items_append(&tp->items, id)) {
            velo_ast_free(id);
            return false;
        }
        id->text = reify_own_text(ctx, owner_program, bytes, len);
        if (id->text == NULL) {
            return false;
        }
        id->text_len = (uint32_t)len;
    }
    return true;
}

/* TaskDecl fields, index order: 0 name, 1 params, 2 has_ret, 3 ret_type,
 * 4 body, 5 doc. Mints a VELO_AST_TASK_DECL exactly as parse_method would
 * have (text=name, items=params, a=return type or NULL, b=body block,
 * doc=docstring lexeme or NULL) — the checker/backends cannot tell this
 * apart from a hand-written method.
 *
 * `doc`: an empty string reifies to `n->doc =
 * NULL` (ast.h's "NULL when there is none"), matching `mint`'s own
 * calloc-zeroed default with nothing further to do. A NON-empty one is
 * validated `"""`-opened and `"""`-closed BEFORE minting — CLAUDE.md's
 * Docstrings invariant ("ALWAYS TRIPLE-QUOTED... a consumer may rely on the
 * lexeme opening with `\"\"\"`", the C backend's comment reflow relies on
 * this with NO fallback) is a PARSER invariant everywhere else in this
 * compiler; reify is the one path that can hand a node->doc to the rest of
 * the compiler WITHOUT going through the parser, so it is the one place
 * that must re-check it explicitly rather than trust the value. A
 * malformed one is refused via ctx->reify_err, naming the task, rather than
 * minting a docstring slot the comment reflow would then read out of
 * bounds or misrender. */
static velo_ast_node_t *
reify_taskdecl(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
               velo_ast_node_t *owner_program,
               const struct velo_lang_struct *value, const velo_ast_node_t *at)
{
    if (value == NULL ||
        astval_decl_lookup(decls, velo_lang_struct_decl(value)) !=
            VELO_ASTVAL_TASKDECL) {
        return NULL;
    }
    const char *name;
    size_t name_len;
    if (!str_field_bytes(value, 0, &name, &name_len) ||
        !reify_name_ok(ctx, "a TaskDecl's", name, name_len, REIFY_NAME_ERROR)) {
        return NULL;
    }
    velo_ast_node_t *n = reify_mint(ctx, VELO_AST_TASK_DECL, at);
    if (n == NULL) {
        return NULL;
    }
    n->text = reify_own_text(ctx, owner_program, name, name_len);
    if (n->text == NULL) {
        velo_ast_free(n);
        return NULL;
    }
    n->text_len = name_len;
    if (!reify_param_list_into(ctx, decls, owner_program,
                               astval_fget_list(value, 1), at, &n->items)) {
        velo_ast_free(n);
        return NULL;
    }
    if (astval_fget_bool(value, 2)) {
        n->a = reify_type(ctx, decls, owner_program,
                          astval_fget_struct(value, 3), at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
    }
    /* `has_body`, field 7: a body-less @extern/@native task
     * (common in the stdlib's FFI modules) has `n->b == NULL`, same as a
     * hand-parsed one -- see ast.velo's own doc on why `body` (field 4)
     * alone cannot say so (both an absent and a genuinely empty body
     * reflect to `[]`). */
    if (astval_fget_bool(value, 7)) {
        velo_ast_node_t *body = reify_mint(ctx, VELO_AST_BLOCK, at);
        if (body == NULL || !reify_stmt_list_into(ctx, decls, owner_program,
                                                  astval_fget_list(value, 4),
                                                  at, &body->items)) {
            velo_ast_free(body);
            velo_ast_free(n);
            return NULL;
        }
        n->b = body;
    }
    const char *doc_bytes;
    size_t doc_len;
    if (!str_field_bytes(value, 5, &doc_bytes, &doc_len)) {
        velo_ast_free(n);
        return NULL;
    }
    if (doc_len > 0) {
        if (doc_len < 6 || memcmp(doc_bytes, "\"\"\"", 3) != 0 ||
            memcmp(doc_bytes + doc_len - 3, "\"\"\"", 3) != 0) {
            reify_err_set(ctx,
                          "TaskDecl '%.*s': doc must be triple-quoted "
                          "(\"\"\"...\"\"\"), like every docstring",
                          (int)name_len, name);
            velo_ast_free(n);
            return NULL;
        }
        /* And ONE string lexeme, as the parser's docstring always is. */
        if (!reify_literal_lexeme_ok(ctx, VELO_ASTVAL_STR, doc_bytes,
                                     doc_len)) {
            velo_ast_free(n);
            return NULL;
        }
        n->doc = reify_own_text(ctx, owner_program, doc_bytes, doc_len);
        if (n->doc == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        n->doc_len = (uint32_t)doc_len;
    }
    /* `is_async`, field 6 (DEC-TM-9 review follow-up):
     * set unconditionally onto the minted declaration's own `flag` --
     * nothing about minting a TASK_DECL makes async illegal, so this
     * field is never refused (see ast.velo's own doc). */
    n->flag = astval_fget_bool(value, 6);
    /* `is_generator`, field 8 (review follow-up): set
     * unconditionally onto its own dedicated marker, mirroring `is_async`
     * exactly -- never refused. */
    n->is_generator = astval_fget_bool(value, 8);
    /* `metas`, field 9: mints exactly the `metas` list it
     * is handed -- NEVER refused and NEVER inherited from anywhere else.
     * See ast.velo's own TaskDecl.metas doc for why the default (`[]`) is
     * what keeps a sibling from silently re-decorating itself with its
     * own invoking item macro. */
    if (!reify_meta_list_into(ctx, decls, owner_program,
                              astval_fget_list(value, 9), at, &n->metas) ||
        !reify_type_params(ctx, owner_program, astval_fget_list(value, 10), at,
                           n)) {
        velo_ast_free(n);
        return NULL;
    }
    return n;
}

bool
velo_astvalue_reify_decl_list(velo_astvalue_ctx_t *ctx,
                              const velo_astvalue_decls_t *decls,
                              velo_ast_node_t *owner_program,
                              const struct velo_lang_list *l,
                              const velo_ast_node_t *at, velo_ast_list_t *out)
{
    if (l == NULL) {
        return false;
    }
    for (size_t i = 0; i < velo_lang_list_len(l); i++) {
        velo_ast_node_t *decl = reify_taskdecl(ctx, decls, owner_program,
                                               astval_list_struct_at(l, i), at);
        if (decl == NULL || !items_append(out, decl)) {
            velo_ast_free(decl);
            return false;
        }
    }
    return true;
}

static velo_ast_node_t *
reify_expr_impl(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                velo_ast_node_t *owner_program,
                const struct velo_lang_struct *value, const velo_ast_node_t *at)
{
    if (value == NULL) {
        return NULL;
    }
    velo_astvalue_kind_t k =
        astval_decl_lookup(decls, velo_lang_struct_decl(value));
    const char *bytes;
    size_t len;
    switch (k) {
    case VELO_ASTVAL_IDENT: {
        if (!str_field_bytes(value, 0, &bytes, &len) ||
            (len > 0 &&
             !reify_name_ok(ctx, "an Ident's", bytes, len, REIFY_NAME_JOINT))) {
            return NULL;
        }
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_IDENT, at);
        if (n == NULL) {
            return NULL;
        }
        if (len > 0) {
            n->text = reify_own_text(ctx, owner_program, bytes, len);
            if (n->text == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->text_len = len;
        }
        /* `builtin` (field 2): re-pin. A pin appears on callee
         * idents and on synthesised ctor idents in other positions, so it is
         * honoured wherever it is set, but only on a real builtin name. */
        if (astval_fget_bool(value, 2)) {
            if (!velo_lang_is_builtin_name(n->text, n->text_len)) {
                reify_err_set(ctx,
                              "Ident: builtin=True on `%.*s`, which is not a "
                              "builtin name",
                              (int)len, bytes);
                velo_ast_free(n);
                return NULL;
            }
            velo_ast_pin_builtin_callee(n);
        }
        return n;
    }
    case VELO_ASTVAL_INT:
    case VELO_ASTVAL_FLOAT:
    case VELO_ASTVAL_STR:
    case VELO_ASTVAL_CHAR:
    case VELO_ASTVAL_BYTES:
    case VELO_ASTVAL_DURATION: {
        /* mirrors reflect_expr's own merged literal group. */
        if (!str_field_bytes(value, 0, &bytes, &len)) {
            return NULL;
        }
        if (!reify_literal_lexeme_ok(ctx, k, bytes, len)) {
            return NULL;
        }
        velo_ast_kind_t nk = astval_ast_kind_from_text_literal(k);
        velo_ast_node_t *n = reify_mint(ctx, nk, at);
        if (n == NULL) {
            return NULL;
        }
        if (len > 0) {
            n->text = reify_own_text(ctx, owner_program, bytes, len);
            if (n->text == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->text_len = len;
        }
        return n;
    }
    case VELO_ASTVAL_BOOL: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_BOOL, at);
        if (n != NULL) {
            n->flag = astval_fget_bool(value, 0);
        }
        return n;
    }
    case VELO_ASTVAL_NONELIT:
        return reify_mint(ctx, VELO_AST_NONE, at);
    case VELO_ASTVAL_BINARY: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_BINARY, at);
        if (n == NULL) {
            return NULL;
        }
        n->op = astval_token_from_binop(astval_fget_int(value, 0));
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 1),
                          at);
        n->b = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 2),
                          at);
        if (n->a == NULL || n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_UNARY: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_UNARY, at);
        if (n == NULL) {
            return NULL;
        }
        n->op = astval_token_from_unop(astval_fget_int(value, 0));
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 1),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_CALL: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_CALL, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        /* `args` (field 1) first, then `kwargs`
         * (field 2) appended -- the parser's own "positional, then
         * VELO_AST_KWARG" item order (ast.h). */
        if (n->a == NULL ||
            !reify_expr_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 1), at, &n->items) ||
            !reify_kwarg_list_into(ctx, decls, owner_program,
                                   astval_fget_list(value, 2), at, &n->items)) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_ATTR: {
        if (!str_field_bytes(value, 1, &bytes, &len) ||
            (len > 0 && !reify_name_ok(ctx, "an Attr's", bytes, len,
                                       REIFY_NAME_ERROR | REIFY_NAME_JOINT))) {
            return NULL;
        }
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_ATTR, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        if (len > 0) {
            n->text = reify_own_text(ctx, owner_program, bytes, len);
            if (n->text == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->text_len = len;
        }
        return n;
    }
    case VELO_ASTVAL_INDEX: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_INDEX, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        n->b = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 1),
                          at);
        if (n->a == NULL || n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_MULTIINDEX: {
        /* `indices` must hold at least one element (it stands for `b` plus
         * every extra `items` entry); an empty list has no `b` and is a
         * reify failure, not an empty subscript. */
        const struct velo_lang_list *l = astval_fget_list(value, 1);
        if (l == NULL || velo_lang_list_len(l) == 0) {
            return NULL;
        }
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_INDEX, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        n->b = reify_expr(ctx, decls, owner_program,
                          velo_lang_list_get_cell(l, 0), at);
        if (n->a == NULL || n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        for (size_t i = 1; i < velo_lang_list_len(l); i++) {
            velo_ast_node_t *elem = reify_expr(
                ctx, decls, owner_program, velo_lang_list_get_cell(l, i), at);
            if (elem == NULL || !items_append(&n->items, elem)) {
                velo_ast_free(elem);
                velo_ast_free(n);
                return NULL;
            }
        }
        return n;
    }
    case VELO_ASTVAL_PROPAGATE: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_TRYPROP, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_LISTLIT:
    case VELO_ASTVAL_TUPLELIT: {
        velo_ast_node_t *n = reify_mint(
            ctx, k == VELO_ASTVAL_LISTLIT ? VELO_AST_LIST : VELO_AST_TUPLE, at);
        if (n == NULL) {
            return NULL;
        }
        if (!reify_expr_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 0), at, &n->items)) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_SETLIT: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_SET, at);
        if (n == NULL) {
            return NULL;
        }
        if (!reify_expr_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 0), at, &n->items)) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_DICTLIT: {
        const struct velo_lang_list *keys = astval_fget_list(value, 0);
        const struct velo_lang_list *values = astval_fget_list(value, 1);
        if (keys == NULL || values == NULL ||
            velo_lang_list_len(keys) != velo_lang_list_len(values)) {
            return NULL;
        }
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_DICT, at);
        if (n == NULL) {
            return NULL;
        }
        const struct velo_lang_list *kl = keys;
        const struct velo_lang_list *vl = values;
        for (size_t i = 0; i < velo_lang_list_len(kl); i++) {
            velo_ast_node_t *kn = reify_expr(
                ctx, decls, owner_program, velo_lang_list_get_cell(kl, i), at);
            if (kn == NULL || !items_append(&n->items, kn)) {
                velo_ast_free(kn);
                velo_ast_free(n);
                return NULL;
            }
            velo_ast_node_t *vn = reify_expr(
                ctx, decls, owner_program, velo_lang_list_get_cell(vl, i), at);
            if (vn == NULL || !items_append(&n->items, vn)) {
                velo_ast_free(vn);
                velo_ast_free(n);
                return NULL;
            }
        }
        return n;
    }
    case VELO_ASTVAL_COND: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_COND, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        n->b = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 1),
                          at);
        n->c = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 2),
                          at);
        if (n->a == NULL || n->b == NULL || n->c == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_SLICE: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_SLICE, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        if (astval_fget_bool(value, 1)) {
            n->b = reify_expr(ctx, decls, owner_program,
                              astval_fget_sum(value, 2), at);
            if (n->b == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        if (astval_fget_bool(value, 3)) {
            n->c = reify_expr(ctx, decls, owner_program,
                              astval_fget_sum(value, 4), at);
            if (n->c == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        if (astval_fget_bool(value, 5)) {
            velo_ast_node_t *step = reify_expr(ctx, decls, owner_program,
                                               astval_fget_sum(value, 6), at);
            if (step == NULL || !items_append(&n->items, step)) {
                velo_ast_free(step);
                velo_ast_free(n);
                return NULL;
            }
        }
        return n;
    }
    case VELO_ASTVAL_OPAQUE:
        return reify_opaque(ctx, owner_program, value);
    default:
        return NULL;
    }
}

/* A fresh BLOCK holding the reified `List[Stmt]` @p list, or NULL. */
static velo_ast_node_t *
reify_body(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
           velo_ast_node_t *owner_program, const struct velo_lang_list *list,
           const velo_ast_node_t *at)
{
    velo_ast_node_t *body = reify_mint(ctx, VELO_AST_BLOCK, at);
    if (body == NULL || !reify_stmt_list_into(ctx, decls, owner_program, list,
                                              at, &body->items)) {
        velo_ast_free(body);
        return NULL;
    }
    return body;
}

/* Copies the `str` field @p i of @p value, a name (reify_name_ok's @p what
 * and @p allow), into @p n's own `text` (left NULL for an empty string, as
 * the parser leaves an absent name). */
static bool
reify_text_field(velo_astvalue_ctx_t *ctx, velo_ast_node_t *owner_program,
                 const struct velo_lang_struct *value, size_t i,
                 const char *what, unsigned allow, velo_ast_node_t *n)
{
    const char *bytes;
    size_t len;
    if (!str_field_bytes(value, i, &bytes, &len)) {
        return false;
    }
    if (len > 0) {
        if (!reify_name_ok(ctx, what, bytes, len, allow)) {
            return false;
        }
        n->text = reify_own_text(ctx, owner_program, bytes, len);
        if (n->text == NULL) {
            return false;
        }
        n->text_len = len;
    }
    return true;
}

/* The inverse of reflect_pattern: a PatKind outside the
 * curated range, a LITERAL without its one element, or a sub-pattern list
 * on any other kind is a reify ERROR, never a silently different pattern. */
static velo_ast_node_t *reify_pattern_impl(velo_astvalue_ctx_t *ctx,
                                           const velo_astvalue_decls_t *decls,
                                           velo_ast_node_t *owner_program,
                                           const struct velo_lang_struct *value,
                                           const velo_ast_node_t *at);

/* reify_pattern_impl behind reify_enter: a Type or Pattern value can share a
 * node and nest as an Expr can, so it takes the same entry check and depth. */
static velo_ast_node_t *
reify_pattern(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
              velo_ast_node_t *owner_program,
              const struct velo_lang_struct *value, const velo_ast_node_t *at)
{
    if (!reify_enter(ctx)) {
        return NULL;
    }
    ctx->reify_depth++;
    velo_ast_node_t *n =
        reify_pattern_impl(ctx, decls, owner_program, value, at);
    ctx->reify_depth--;
    return n;
}

static velo_ast_node_t *
reify_pattern_impl(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                   velo_ast_node_t *owner_program,
                   const struct velo_lang_struct *value,
                   const velo_ast_node_t *at)
{
    if (value == NULL ||
        astval_decl_lookup(decls, velo_lang_struct_decl(value)) !=
            VELO_ASTVAL_PATTERN) {
        return NULL;
    }
    int64_t kind = astval_fget_int(value, 0);
    if (kind < VELO_AST_PAT_WILDCARD || kind > VELO_AST_PAT_OR) {
        reify_err_set(ctx, "a Pattern's kind %lld is not a curated PatKind",
                      (long long)kind);
        return NULL;
    }
    const struct velo_lang_list *lit = astval_fget_list(value, 2);
    const struct velo_lang_list *subs = astval_fget_list(value, 3);
    size_t nlit = lit != NULL ? velo_lang_list_len(lit) : 0;
    size_t nsub = subs != NULL ? velo_lang_list_len(subs) : 0;
    bool takes_subs = kind == VELO_AST_PAT_STRUCT || kind == VELO_AST_PAT_OR;
    if ((kind == VELO_AST_PAT_LITERAL) != (nlit == 1) || nlit > 1 ||
        (!takes_subs && nsub > 0)) {
        reify_err_set(ctx, "a Pattern's literal/subpatterns do not fit its "
                           "kind");
        return NULL;
    }
    /* CAPTURE/STRUCT need a name; every other kind must not carry one. */
    bool takes_name =
        kind == VELO_AST_PAT_CAPTURE || kind == VELO_AST_PAT_STRUCT;
    const char *nbytes;
    size_t nlen;
    if (!str_field_bytes(value, 1, &nbytes, &nlen)) {
        return NULL;
    }
    if (takes_name != (nlen > 0)) {
        reify_err_set(ctx, takes_name
                               ? "a capture/struct Pattern needs a name"
                               : "a wildcard/literal/or Pattern takes no "
                                 "name");
        return NULL;
    }
    velo_ast_node_t *n = reify_mint(ctx, VELO_AST_PATTERN, at);
    if (n == NULL) {
        return NULL;
    }
    n->aux = (int)kind;
    if (takes_name &&
        !reify_text_field(ctx, owner_program, value, 1, "a Pattern's",
                          REIFY_NAME_DOTTED | REIFY_NAME_JOINT, n)) {
        velo_ast_free(n);
        return NULL;
    }
    if (kind == VELO_AST_PAT_STRUCT) {
        /* `mod.Name`: the module path becomes the IDENT on `a`, as the
         * parser stores a dotted struct pattern. */
        const char *dot = NULL;
        for (size_t i = 0; i < n->text_len; i++) {
            if (n->text[i] == '.') {
                dot = n->text + i;
            }
        }
        if (dot != NULL &&
            (dot == n->text || dot + 1 == n->text + n->text_len)) {
            reify_err_set(ctx, "a struct Pattern's name has an empty module "
                               "or struct segment");
            velo_ast_free(n);
            return NULL;
        }
        if (dot != NULL) {
            velo_ast_node_t *mod = reify_mint(ctx, VELO_AST_IDENT, at);
            if (mod == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            mod->text = n->text;
            mod->text_len = (uint32_t)(dot - n->text);
            reify_apply_pos(owner_program, value, mod);
            n->a = mod;
            n->text_len -= (uint32_t)(dot - n->text) + 1;
            n->text = dot + 1;
        }
    }
    if (nlit == 1) {
        n->a = reify_expr(ctx, decls, owner_program,
                          velo_lang_list_get_cell(lit, 0), at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
    }
    for (size_t i = 0; i < nsub; i++) {
        velo_ast_node_t *sp = reify_pattern(ctx, decls, owner_program,
                                            astval_list_struct_at(subs, i), at);
        if (sp == NULL || !items_append(&n->items, sp)) {
            velo_ast_free(sp);
            velo_ast_free(n);
            return NULL;
        }
    }
    /* `pos` is the struct's own last field, as on every Expr/Stmt member;
     * reify_apply_pos reads it by position. */
    reify_apply_pos(owner_program, value, n);
    return n;
}

static velo_ast_node_t *
reify_stmt_impl(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                velo_ast_node_t *owner_program,
                const struct velo_lang_struct *value, const velo_ast_node_t *at)
{
    if (value == NULL) {
        return NULL;
    }
    velo_astvalue_kind_t k =
        astval_decl_lookup(decls, velo_lang_struct_decl(value));
    const char *bytes;
    size_t len;
    switch (k) {
    case VELO_ASTVAL_LET: {
        if (!str_field_bytes(value, 0, &bytes, &len) ||
            (len > 0 &&
             !reify_name_ok(ctx, "a Let's", bytes, len, REIFY_NAME_JOINT))) {
            return NULL;
        }
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_LET, at);
        if (n == NULL) {
            return NULL;
        }
        if (len > 0) {
            n->text = reify_own_text(ctx, owner_program, bytes, len);
            if (n->text == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->text_len = len;
        }
        n->flag = astval_fget_bool(value, 1);
        if (astval_fget_bool(value, 2)) {
            n->a = reify_type(ctx, decls, owner_program,
                              astval_fget_struct(value, 3), at);
            if (n->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        if (astval_fget_bool(value, 4)) {
            n->b = reify_expr(ctx, decls, owner_program,
                              astval_fget_sum(value, 5), at);
            if (n->b == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        return n;
    }
    case VELO_ASTVAL_ASSIGN: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_ASSIGN, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        n->op = astval_token_from_assignop(astval_fget_int(value, 1));
        n->b = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 2),
                          at);
        if (n->a == NULL || n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return velo_ast_assign_to_discard(n);
    }
    case VELO_ASTVAL_EXPRSTMT: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_EXPR_STMT, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_RETURN: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_RETURN, at);
        if (n == NULL) {
            return NULL;
        }
        if (astval_fget_bool(value, 0)) {
            n->a = reify_expr(ctx, decls, owner_program,
                              astval_fget_sum(value, 1), at);
            if (n->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        return n;
    }
    case VELO_ASTVAL_FAIL: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_FAIL, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_IF: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_IF, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        velo_ast_node_t *then_blk = reify_mint(ctx, VELO_AST_BLOCK, at);
        if (n->a == NULL || then_blk == NULL ||
            !reify_stmt_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 1), at,
                                  &then_blk->items)) {
            velo_ast_free(then_blk);
            velo_ast_free(n);
            return NULL;
        }
        n->b = then_blk;
        /* else_body empty -> no else; non-empty -> always a BLOCK, even
         * when it came from an `elif` (see the module doc on `If`: this
         * loses no distinction the parser itself preserves any better). */
        const struct velo_lang_list *else_body = astval_fget_list(value, 2);
        if (else_body != NULL && velo_lang_list_len(else_body) > 0) {
            velo_ast_node_t *else_blk = reify_mint(ctx, VELO_AST_BLOCK, at);
            if (else_blk == NULL ||
                !reify_stmt_list_into(ctx, decls, owner_program, else_body, at,
                                      &else_blk->items)) {
                velo_ast_free(else_blk);
                velo_ast_free(n);
                return NULL;
            }
            n->c = else_blk;
        }
        return n;
    }
    case VELO_ASTVAL_WHILE: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_WHILE, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        velo_ast_node_t *body = reify_mint(ctx, VELO_AST_BLOCK, at);
        if (n->a == NULL || body == NULL ||
            !reify_stmt_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 1), at,
                                  &body->items)) {
            velo_ast_free(body);
            velo_ast_free(n);
            return NULL;
        }
        n->b = body;
        if (astval_fget_bool(value, 2) &&
            str_field_bytes(value, 3, &bytes, &len) && len > 0) {
            n->label = reify_name_ok(ctx, "a While label's", bytes, len,
                                     REIFY_NAME_JOINT)
                           ? reify_own_text(ctx, owner_program, bytes, len)
                           : NULL;
            if (n->label == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->label_len = len;
        }
        /* `is_coop`, field 4: set unconditionally onto the
         * minted node's own `flag` -- see ast.velo's While.is_coop doc. */
        n->flag = astval_fget_bool(value, 4);
        return n;
    }
    case VELO_ASTVAL_FOR: {
        if (!str_field_bytes(value, 0, &bytes, &len) ||
            (len > 0 &&
             !reify_name_ok(ctx, "a For's", bytes, len, REIFY_NAME_JOINT))) {
            return NULL;
        }
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_FOR, at);
        if (n == NULL) {
            return NULL;
        }
        if (len > 0) {
            n->text = reify_own_text(ctx, owner_program, bytes, len);
            if (n->text == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->text_len = len;
        }
        if (astval_fget_bool(value, 1)) {
            n->a = reify_type(ctx, decls, owner_program,
                              astval_fget_struct(value, 2), at);
            if (n->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        n->b = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 3),
                          at);
        velo_ast_node_t *body = reify_mint(ctx, VELO_AST_BLOCK, at);
        if (n->b == NULL || body == NULL ||
            !reify_stmt_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 4), at,
                                  &body->items)) {
            velo_ast_free(body);
            velo_ast_free(n);
            return NULL;
        }
        n->c = body;
        if (astval_fget_bool(value, 5) &&
            str_field_bytes(value, 6, &bytes, &len) && len > 0) {
            n->label = reify_name_ok(ctx, "a For label's", bytes, len,
                                     REIFY_NAME_JOINT)
                           ? reify_own_text(ctx, owner_program, bytes, len)
                           : NULL;
            if (n->label == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->label_len = len;
        }
        /* `is_coop`, field 7: see ast.velo's While.is_coop
         * doc (mirrored exactly for `For`). */
        n->flag = astval_fget_bool(value, 7);
        return n;
    }
    case VELO_ASTVAL_BLOCK: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_BLOCK, at);
        if (n == NULL) {
            return NULL;
        }
        if (!reify_stmt_list_into(ctx, decls, owner_program,
                                  astval_fget_list(value, 0), at, &n->items)) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_PASS:
        return reify_mint(ctx, VELO_AST_PASS, at);
    case VELO_ASTVAL_BREAK:
    case VELO_ASTVAL_CONTINUE: {
        velo_ast_node_t *n = reify_mint(
            ctx, k == VELO_ASTVAL_BREAK ? VELO_AST_BREAK : VELO_AST_CONTINUE,
            at);
        if (n == NULL) {
            return NULL;
        }
        if (astval_fget_bool(value, 0)) {
            const char *lbytes;
            size_t llen;
            if (!str_field_bytes(value, 1, &lbytes, &llen) ||
                !reify_name_ok(ctx, "a Break/Continue label's", lbytes, llen,
                               REIFY_NAME_JOINT)) {
                velo_ast_free(n);
                return NULL;
            }
            n->text = reify_own_text(ctx, owner_program, lbytes, llen);
            if (n->text == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            n->text_len = llen;
        }
        return n;
    }
    case VELO_ASTVAL_SLEEP: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_SLEEP, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_DEFER: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_DEFER, at);
        if (n == NULL) {
            return NULL;
        }
        velo_ast_node_t *body = reify_mint(ctx, VELO_AST_BLOCK, at);
        if (body == NULL || !reify_stmt_list_into(ctx, decls, owner_program,
                                                  astval_fget_list(value, 0),
                                                  at, &body->items)) {
            velo_ast_free(body);
            velo_ast_free(n);
            return NULL;
        }
        n->b = body;
        /* `on_error_only` -- set unconditionally onto the minted node's
         * own `flag` (ast.h: `flag = errdefer`). */
        n->flag = astval_fget_bool(value, 1);
        return n;
    }
    case VELO_ASTVAL_WITH: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_WITH, at);
        if (n == NULL) {
            return NULL;
        }
        if (!reify_text_field(ctx, owner_program, value, 0, "a With's",
                              REIFY_NAME_JOINT, n)) {
            velo_ast_free(n);
            return NULL;
        }
        if (astval_fget_bool(value, 1)) {
            n->a = reify_expr(ctx, decls, owner_program,
                              astval_fget_sum(value, 2), at);
            if (n->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
        }
        if (astval_fget_bool(value, 3)) {
            n->c = reify_expr(ctx, decls, owner_program,
                              astval_fget_sum(value, 4), at);
            if (n->c == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            /* `flag` stays clear, as the parser leaves it: the checker
             * copies a literal `isolate=` onto it (ast.h), and does so
             * again when it checks the reified tree. */
        }
        n->b = reify_body(ctx, decls, owner_program, astval_fget_list(value, 5),
                          at);
        if (n->b == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        return n;
    }
    case VELO_ASTVAL_MATCH: {
        velo_ast_node_t *n = reify_mint(ctx, VELO_AST_MATCH, at);
        if (n == NULL) {
            return NULL;
        }
        n->a = reify_expr(ctx, decls, owner_program, astval_fget_sum(value, 0),
                          at);
        const struct velo_lang_list *arms = astval_fget_list(value, 1);
        if (n->a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        if (arms == NULL) {
            reify_err_set(ctx, "a Match's arms is not a list");
            velo_ast_free(n);
            return NULL;
        }
        for (size_t i = 0; i < velo_lang_list_len(arms); i++) {
            const struct velo_lang_struct *av = astval_list_struct_at(arms, i);
            if (av == NULL ||
                astval_decl_lookup(decls, velo_lang_struct_decl(av)) !=
                    VELO_ASTVAL_MATCHARM) {
                reify_err_set(ctx, "a Match arm is not a MatchArm");
                velo_ast_free(n);
                return NULL;
            }
            velo_ast_node_t *arm = reify_mint(ctx, VELO_AST_MATCH_CASE, at);
            if (arm == NULL || !items_append(&n->items, arm)) {
                velo_ast_free(arm);
                velo_ast_free(n);
                return NULL;
            }
            arm->a = reify_pattern(ctx, decls, owner_program,
                                   astval_fget_struct(av, 0), at);
            if (arm->a == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            if (astval_fget_bool(av, 1)) {
                arm->b = reify_expr(ctx, decls, owner_program,
                                    astval_fget_sum(av, 2), at);
                if (arm->b == NULL) {
                    velo_ast_free(n);
                    return NULL;
                }
            }
            arm->c = reify_body(ctx, decls, owner_program,
                                astval_fget_list(av, 3), at);
            if (arm->c == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            reify_apply_pos(owner_program, av, arm);
        }
        return n;
    }
    case VELO_ASTVAL_OPAQUE:
        return reify_opaque(ctx, owner_program, value);
    default:
        return NULL;
    }
}

velo_ast_node_t *
velo_astvalue_reify_expr(velo_astvalue_ctx_t *ctx,
                         const velo_astvalue_decls_t *decls,
                         velo_ast_node_t *owner_program, velo_lang_cell_t value,
                         const velo_ast_node_t *at)
{
    return reify_expr(ctx, decls, owner_program, value, at);
}

velo_ast_node_t *
velo_astvalue_reify_stmt(velo_astvalue_ctx_t *ctx,
                         const velo_astvalue_decls_t *decls,
                         velo_ast_node_t *owner_program, velo_lang_cell_t value,
                         const velo_ast_node_t *at)
{
    return reify_stmt(ctx, decls, owner_program, value, at);
}

/* The MacroError struct @p value holds, or NULL when it holds none. Only an
 * error union holds a MacroError, and its discriminant is the cell's tag:
 * the ok half may be a list (`List[TaskDecl] ! MacroError`) or a struct
 * (`Expr ! MacroError`), so the tag is data here, and the decl then names
 * the struct. */
static const struct velo_lang_struct *
macro_error_struct(const velo_astvalue_decls_t *decls, velo_lang_cell_t value,
                   velo_lang_type_kind_t kind)
{
    if (kind != VELO_LT_ERRUNION ||
        VELO_LANG_CELL_TAG_READ(value) != VELO_LANG_STRUCT) {
        return NULL;
    }
    const struct velo_lang_struct *err = velo_lang_cell_payload(value).as.strct;
    if (err == NULL || astval_decl_lookup(decls, velo_lang_struct_decl(err)) !=
                           VELO_ASTVAL_MACRO_ERROR) {
        return NULL;
    }
    return err;
}

bool
velo_astvalue_macro_error_pos(const velo_astvalue_decls_t *decls,
                              const velo_ast_node_t *owner_program,
                              velo_lang_cell_t value,
                              velo_lang_type_kind_t kind, velo_ast_node_t *at)
{
    const struct velo_lang_struct *err = macro_error_struct(decls, value, kind);
    /* `MacroError.pos` (ast.velo) is field 1 -- FIELD-INDEX COUPLING, per
     * astvalue.c's header comment. */
    if (err == NULL || velo_lang_struct_nfields(err) < 2 ||
        velo_lang_struct_layout_of(err)->kinds[1] != VELO_LT_LIST) {
        return false;
    }
    return reify_source_pos(owner_program, astval_fget_list(err, 1), at);
}

bool
velo_astvalue_macro_error_msg(const velo_astvalue_decls_t *decls,
                              velo_lang_cell_t value,
                              velo_lang_type_kind_t kind, char *buf,
                              size_t buf_size)
{
    const struct velo_lang_struct *err = macro_error_struct(decls, value, kind);
    if (err == NULL) {
        return false;
    }
    if (buf == NULL || buf_size == 0) {
        return true;
    }
    static const char ellipsis[] = "...";
    if (buf_size < sizeof(ellipsis) + 1) {
        /* Below the documented >= 5 contract (room for one content byte,
         * "...", and the NUL): every caller today respects it, but this
         * makes the floor STRUCTURAL rather than merely contractual —
         * review-caught, `keep = buf_size - sizeof(ellipsis)` below would
         * otherwise underflow into a stack-smashing memcpy for buf_size
         * 1-3. */
        buf[0] = '\0';
        return true;
    }
    /* `MacroError.msg` (ast.velo) is field 0 -- FIELD-INDEX COUPLING, per
     * astvalue.c's header comment. */
    const char *bytes = NULL;
    size_t len = 0;
    if (!str_field_bytes(err, 0, &bytes, &len)) {
        buf[0] = '\0';
        return true;
    }
    if (len < buf_size) {
        memcpy(buf, bytes, len);
        buf[len] = '\0';
    } else {
        /* VISIBLE truncation, never silent -- see astvalue.h's doc. Keep at
         * least 1 content byte before the ellipsis; the guard above rules
         * out an underflow here. */
        size_t keep = buf_size - sizeof(ellipsis);
        memcpy(buf, bytes, keep);
        memcpy(buf + keep, ellipsis, sizeof(ellipsis)); /* includes the NUL */
    }
    return true;
}
