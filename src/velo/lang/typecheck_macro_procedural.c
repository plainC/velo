/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_macro_procedural.c
 * @brief The `@macro` procedural tier: purity check, sub-program and sub-VM
 * expansion.
 *
 * S3: a macro body that is ordinary compile-time velo runs on a private
 * sub-VM; this file checks its purity, builds the sub-program it runs in,
 * reflects the bound arguments and reifies the ast.Expr/ast.Stmt result.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_module.h" /* the path fold, time.sleep lowering */
#include "velo/lang/list.h"       /* velo_lang_list_pool_t (macro system S3) */
#include "velo/lang/mangle.h" /* the joint a mono clone's name is built on */
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/meta.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h" /* velo_lang_struct_pool_t (macro system S3) */
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h"
#include "velo/lang/vm.h" /* the sub-VM macro bodies run on (macro system S3) */

/* ==========================================================================
 * MACRO SYSTEM S3 — the procedural (compile-time-function) tier
 * (docs/macros-design.md, DEC-MACRO-3/7/8). A `@macro` task whose body is not
 * `return @quote…` (macro_task_shape's template-shape test, in
 * typecheck_macro.c) is ordinary compile-time velo that computes and returns an
 * `ast.Expr`/ `ast.Stmt` value. It runs on a private,
 * independently-checked-and-compiled CLONE of the program
 * (macro_ensure_subprogram — the two-tc_t aliasing argument is in its own doc
 * comment and the S3 commit message), on a fresh, no-park, fuel-capped sub-VM
 * (velo_lang_macro_run, vm.c), and its result is REIFIED (astvalue.c) into an
 * ordinary velo_ast_node_t tree, then put through the SAME hygienic-rename +
 * free-reference discipline S2's template tier uses (DEC-MACRO-5) before it is
 * spliced. ==========================
 * ====================================================================== */

/** Ceiling on how many DISTINCT declarations one purity walk (macro_check_
 *  purity, below) will track as "already visited" before it stops
 *  deduplicating repeat calls into an already-cleared decl. Generous: a
 *  procedural macro's own call graph is expected to be small. Not a
 *  correctness bound — a walk that exceeds it still terminates (the AST is
 *  finite) and still finds every violation, only slower on a program that
 *  legitimately has this many distinct pure helpers reachable from one
 *  macro. */
#define VELO_LANG_MACRO_PURITY_MAX_VISITED 256
_Static_assert(VELO_LANG_MACRO_PURITY_MAX_VISITED <= TC_NODEPTR_SCRATCH_LEN,
               "tc_nodeptr_push's pool entries are too small");

/* True for a statement/expression KIND that is always an effect regardless
 * of what it sits inside (DEC-MACRO-7 point 3's "may not park" clause) —
 * checked syntactically, so this needs no type information and catches a
 * park even inside a callee this walk otherwise has no reason to visit
 * (an argument expression, a comprehension). The sub-VM's `no_park` flag
 * (velo_lang_macro_run) is the runtime backstop for anything this
 * enumeration misses. */
static bool
macro_kind_is_parking(velo_ast_kind_t k)
{
    return k == VELO_AST_AWAIT || k == VELO_AST_SPAWN || k == VELO_AST_WITH ||
           k == VELO_AST_SELECT || k == VELO_AST_SLEEP;
}

/* IO by NAME (DEC-MACRO-7 point 3: "or perform IO (print, open/read/write,
 * sockets — refused by the same walk over builtin call kinds)"). `print` in
 * particular resolves to NO declaration at all — it is a checker special
 * case (see the `name_eq(callee, "print")` call site), not a task with a
 * `.b == NULL` body — so the decl-resolution check above cannot see it: a
 * macro body with a bare `print("...")` was confirmed (review) to run
 * during `--quiet` compilation and print, undetected, before this existed.
 * Checked by NAME regardless of whether the callee resolves to a
 * declaration in `sub` at all — a heuristic list, like macro_kind_is_
 * parking's node-kind enumeration, not a resolved-signature check. */
static bool
macro_name_is_io(const char *name, uint32_t len)
{
    static const char *const io_names[] = {
        "print",
        "open",
        "read",
        "write",
        "connect",
        "listen",
        "listen_shared",
        "subprocess_socket",
        "accept",
        "sock_send",
        "sock_recv",
        "sock_read",
        "sock_write",
        "sock_read_bytes",
        "sock_write_bytes",
    };
    for (size_t i = 0; i < sizeof(io_names) / sizeof(io_names[0]); i++) {
        size_t nlen = strlen(io_names[i]);
        if (len == nlen && memcmp(name, io_names[i], nlen) == 0) {
            return true;
        }
    }
    return false;
}

/* The module @p base (an IDENT) names as a qualifier in module @p mod: the
 * target of an `import X [as Y]` that @p mod wrote, else -1. */
static int
macro_qualifier_module(const velo_ast_node_t *program, uint16_t mod,
                       const velo_ast_node_t *base)
{
    if (base == NULL || base->kind != VELO_AST_IDENT) {
        return -1;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag || imp->mod_id != mod) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen);
        if (qlen == base->text_len && memcmp(q, base->text, qlen) == 0) {
            return (int)imp->import_from;
        }
    }
    return -1;
}

/* A walk's cursor over the top-level tasks a name may denote: see
 * macro_named_tasks_init. */
typedef struct {
    const velo_ast_node_t *program;
    uint16_t mod;
    const char *name;
    uint32_t len;
    int qual_mod;     /* `q.name`: the module q names; -1 for a plain name */
    const char *real; /* `from X import real as name` in mod, else NULL */
    uint32_t real_len;
    size_t at;
} macro_named_tasks_t;

/* Start a cursor over the top-level tasks of @p program that @p ref, written
 * in module @p mod, can name: an IDENT through @p mod's import scope
 * (velo_ast_reachable_as, so an alias too), an ATTR `q.name` through the
 * module qualifier q that @p mod imported. Any other node names none. A
 * local that shadows a task's name still yields that task: callers want
 * every candidate, never fewer. */
static void
macro_named_tasks_init(macro_named_tasks_t *it, const velo_ast_node_t *program,
                       uint16_t mod, const velo_ast_node_t *ref)
{
    *it = (macro_named_tasks_t){program, mod, NULL, 0, -1, NULL, 0, 0};
    if (ref->kind == VELO_AST_ATTR) {
        it->qual_mod = macro_qualifier_module(program, mod, ref->a);
        if (it->qual_mod >= 0) {
            it->name = ref->text;
            it->len = ref->text_len;
        }
    } else if (ref->kind == VELO_AST_IDENT) {
        it->name = ref->text;
        it->len = ref->text_len;
        for (size_t i = 0; i < program->items.count && it->real == NULL; i++) {
            const velo_ast_node_t *imp = program->items.items[i];
            if (imp->kind != VELO_AST_IMPORT || imp->flag ||
                imp->mod_id != mod) {
                continue;
            }
            for (size_t k = 0; k < imp->items.count; k++) {
                const velo_ast_node_t *nm = imp->items.items[k];
                if (nm->a != NULL && nm->a->text_len == it->len &&
                    memcmp(nm->a->text, it->name, it->len) == 0) {
                    it->real = nm->text;
                    it->real_len = nm->text_len;
                    break;
                }
            }
        }
    }
    if (it->name == NULL) {
        it->at = program->items.count;
    }
}

/* The next task macro_named_tasks_init's @p it denotes, else NULL. */
static const velo_ast_node_t *
macro_named_tasks_next(macro_named_tasks_t *it)
{
    const velo_ast_node_t *program = it->program;
    while (it->at < program->items.count) {
        const velo_ast_node_t *d = program->items.items[it->at++];
        if (d->kind != VELO_AST_TASK_DECL || d->text == NULL) {
            continue;
        }
        if (it->qual_mod >= 0) {
            if (d->mod_id == (uint16_t)it->qual_mod && d->text_len == it->len &&
                memcmp(d->text, it->name, it->len) == 0) {
                return d;
            }
            continue;
        }
        /* Only a task spelled like the name, or like the real name an
         * alias stands for, can answer: the scope query stays off the
         * rest. */
        bool spelled =
            d->text_len == it->len && memcmp(d->text, it->name, it->len) == 0;
        bool aliased = it->real != NULL && d->text_len == it->real_len &&
                       memcmp(d->text, it->real, it->real_len) == 0;
        if ((spelled || aliased) &&
            velo_ast_reachable_as(program, it->mod, d, it->name, it->len)) {
            return d;
        }
    }
    return NULL;
}

/* A struct method named (name,len) on ANY struct in @p sub — best-effort
 * receiver resolution for a `.name(...)` call: the purity walk has no type
 * information to pick the one real receiver, so it is conservative in the
 * safe direction — it can refuse a call over a legitimate same-named PURE
 * method on some OTHER struct, but it never lets an impure one through
 * unnoticed because a different struct happens to share the name. */
static const velo_ast_node_t *
macro_sub_find_method(const velo_ast_node_t *sub, const char *name,
                      uint32_t len)
{
    for (size_t i = 0; i < sub->items.count; i++) {
        const velo_ast_node_t *d = sub->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || d->b == NULL) {
            continue;
        }
        for (size_t j = 0; j < d->b->items.count; j++) {
            const velo_ast_node_t *m = d->b->items.items[j];
            if (m->text_len == len && m->text != NULL &&
                memcmp(m->text, name, len) == 0) {
                return m;
            }
        }
    }
    return NULL;
}

/* The purity walk itself (DEC-MACRO-7 point 3): does @p node's subtree
 * reach a park, or a call into a BODY-LESS declaration (`@extern`/
 * `@native`/coroutine-extern — externness has no flag of its own; a `.b ==
 * NULL` task IS one, per the census in docs/macros-design.md §1.7)? A call
 * into an ordinary (bodied) declaration RECURSES into it, once per decl
 * (`visited` de-dupes so mutual/self recursion terminates the WALK — it says
 * nothing about whether the recursion terminates at RUN time; that is
 * fuel's job, not this one's). @p root names the invoking `@macro` task, for
 * a diagnostic that reads at the INVOCATION (macro_check_purity's caller),
 * naming the DEFINITION in its text. Returns true (tc_fail already called)
 * on the first violation found. */
static bool macro_purity_violation(tc_t *tc, const velo_ast_node_t *sub,
                                   const velo_ast_node_t *node, uint16_t mod,
                                   const velo_ast_node_t **visited,
                                   size_t *nvisited,
                                   const velo_ast_node_t *root);

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *sub;
    uint16_t mod; /* the module the walked code is written in */
    const velo_ast_node_t **visited;
    size_t *nvisited;
    const velo_ast_node_t *root;
} purity_walk_t;

/* One declaration the walked code may reach through @p name (a call's
 * callee, or a task named as a VALUE): refuse a body-less one, recurse once
 * into a bodied one (in ITS module's scope). Returns true (tc_fail already
 * called) on a violation. */
static bool
macro_purity_callee(const purity_walk_t *w, const velo_ast_node_t *name,
                    const velo_ast_node_t *callee)
{
    tc_t *tc = w->tc;
    const velo_ast_node_t *root = w->root;
    if (callee->b == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, root,
                "macro '%.*s' calls '%.*s', which is an "
                "@extern/@native/coroutine-extern task — a "
                "compile-time macro must be pure "
                "(docs/macros-design.md DEC-MACRO-7)",
                (int)root->text_len, root->text, (int)name->text_len,
                name->text);
        return true;
    }
    for (size_t i = 0; i < *w->nvisited; i++) {
        if (w->visited[i] == callee) {
            return false;
        }
    }
    if (*w->nvisited >= VELO_LANG_MACRO_PURITY_MAX_VISITED) {
        /* FAIL CLOSED, not open: recursing into an unrecorded decl here
         * would make the walk's own recursion unbounded should that decl
         * (transitively) call back into one already on the stack — the AST
         * is finite, but the CALL GRAPH this walk follows is not, once
         * dedup stops (a stack-overflow segfault in the compiler, not
         * merely a slow pass). A macro reaching this many distinct
         * declarations is refused loudly, the same posture
         * macro_name_set_add already takes on its own overflow. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, root,
                "macro '%.*s' reaches too many distinct "
                "declarations to purity-check (max %d)",
                (int)root->text_len, root->text,
                VELO_LANG_MACRO_PURITY_MAX_VISITED);
        return true;
    }
    w->visited[(*w->nvisited)++] = callee;
    return macro_purity_violation(tc, w->sub, callee->b, callee->mod_id,
                                  w->visited, w->nvisited, root);
}

static velo_ast_visit_t
macro_purity_visit(const velo_ast_node_t *node, void *ctx)
{
    const purity_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *sub = w->sub;
    const velo_ast_node_t *root = w->root;
    if (macro_kind_is_parking(node->kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, root,
                "macro '%.*s' may not suspend (sleep/await/spawn/with/"
                "select) — a compile-time macro must be pure "
                "(docs/macros-design.md DEC-MACRO-7)",
                (int)root->text_len, root->text);
        return VELO_AST_VISIT_STOP;
    }
    /* A BARE reference to an @extern/@native/coroutine-extern task —
     * review-caught: taking one's VALUE (passing it as a callback, e.g.
     * `apply1(sqrt, 4.0)`) is itself impure, since the macro's own code can
     * then INVOKE it indirectly with no CALL node at the reference site for
     * the check below to see. Checked here, at every bare IDENT this walk
     * visits (not only a CALL's callee), so a body-less decl's name is
     * refused wherever it appears, and a BODIED task named as a value
     * (`f = helper; f()`, `f = lib.helper` through a module qualifier) is
     * walked as if called. The runtime backstop is the program's
     * `compile_time` flag (vm.h), for whatever this static check still
     * misses (a dunder an operator dispatches to). */
    if (node->kind == VELO_AST_IDENT || node->kind == VELO_AST_ATTR) {
        macro_named_tasks_t it;
        macro_named_tasks_init(&it, sub, w->mod, node);
        for (const velo_ast_node_t *ref = macro_named_tasks_next(&it);
             ref != NULL; ref = macro_named_tasks_next(&it)) {
            if (ref->b != NULL) {
                if (macro_purity_callee(w, node, ref)) {
                    return VELO_AST_VISIT_STOP;
                }
                continue;
            }
            /* Kept SHORT (tc_fail's msg buffer is VELO_LANG_EVAL_ERROR_MAX =
             * 160 bytes; the longer first-draft wording here silently
             * truncated past the very words the caught-by-review case
             * asserts on — a truncated diagnostic is not the same class of
             * bug as a wrong one, but it is still a bug: a real user
             * reading it loses the "by value" distinction the message
             * exists to explain). */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, root,
                    "macro '%.*s' takes '%.*s' (@extern/@native) BY VALUE "
                    "— a compile-time macro must be pure (DEC-MACRO-7)",
                    (int)root->text_len, root->text, (int)node->text_len,
                    node->text);
            return VELO_AST_VISIT_STOP;
        }
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        (node->a->kind == VELO_AST_IDENT || node->a->kind == VELO_AST_ATTR) &&
        macro_name_is_io(node->a->text, node->a->text_len)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, root,
                "macro '%.*s' calls '%.*s', which performs IO — a "
                "compile-time macro must be pure (docs/macros-design.md "
                "DEC-MACRO-7)",
                (int)root->text_len, root->text, (int)node->a->text_len,
                node->a->text);
        return VELO_AST_VISIT_STOP;
    }
    /* A callee resolving to no declaration in `sub` is a BUILTIN (str/list/
     * dict/set/int/float/format, a struct constructor, …) or a macro
     * parameter's own value — pure by DEC-MACRO-7's own allow-list, and
     * this walk does not descend into the language's own implementation of
     * one. Every task the callee may name is walked (a plain name in this
     * module's import scope, `q.name` through a module qualifier), and an
     * ATTR callee may also be a method of any struct. */
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        (node->a->kind == VELO_AST_IDENT || node->a->kind == VELO_AST_ATTR)) {
        macro_named_tasks_t it;
        macro_named_tasks_init(&it, sub, w->mod, node->a);
        for (const velo_ast_node_t *callee = macro_named_tasks_next(&it);
             callee != NULL; callee = macro_named_tasks_next(&it)) {
            if (macro_purity_callee(w, node->a, callee)) {
                return VELO_AST_VISIT_STOP;
            }
        }
        const velo_ast_node_t *method =
            node->a->kind == VELO_AST_ATTR
                ? macro_sub_find_method(sub, node->a->text, node->a->text_len)
                : NULL;
        if (method != NULL && macro_purity_callee(w, node->a, method)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
macro_purity_violation(tc_t *tc, const velo_ast_node_t *sub,
                       const velo_ast_node_t *node, uint16_t mod,
                       const velo_ast_node_t **visited, size_t *nvisited,
                       const velo_ast_node_t *root)
{
    purity_walk_t w = {tc, sub, mod, visited, nvisited, root};
    return velo_ast_visit(node, macro_purity_visit, &w);
}

/* Run the purity walk over every PROCEDURAL `@macro` task's body in the
 * not-yet-stripped sub-program @p sub (has_macro_attr is still true on
 * exactly these clones at this point — macro_ensure_subprogram calls this
 * BEFORE macro_strip_macro_meta; a template-tier macro was never cloned in
 * at all, macro_build_subprogram's own filter). Returns false (tc_fail
 * already called) on the first violation. */
static bool
macro_check_purity(tc_t *tc, const velo_ast_node_t *sub)
{
    for (size_t i = 0; i < sub->items.count; i++) {
        const velo_ast_node_t *d = sub->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || !has_macro_attr(d)) {
            continue;
        }
        /* visited comes from tc's nodeptr-scratch pool. */
        const velo_ast_node_t **visited = tc_nodeptr_push(tc);
        if (visited == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, d, "out of memory");
            return false;
        }
        size_t nvisited = 0;
        bool violation = macro_purity_violation(tc, sub, d->b, d->mod_id,
                                                visited, &nvisited, d);
        tc_nodeptr_pop(tc);
        if (violation) {
            return false;
        }
    }
    return true;
}

/* Unlink and free the `@macro` entry from @p decl's OWN `metas` (a shallow,
 * one-entry shift-down) — turns a cloned PROCEDURAL macro task into an
 * entirely ordinary declaration for the sub-program's independent check,
 * WITHOUT touching has_macro_attr's shared skip in Pass 1/Pass 2 (which
 * stays unconditional for the OUTER program's own tc, so a procedural macro
 * remains uncallable by ordinary syntax there — exactly like a template
 * one, and for the same reason: nothing should ever compile a plain `f(x)`
 * call to a task that drop_macro_decls is about to remove). */
static void
macro_strip_macro_meta(velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->metas.count; i++) {
        velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 5 && m->text != NULL &&
            memcmp(m->text, "macro", 5) == 0) {
            velo_ast_free(m);
            for (size_t j = i; j + 1 < decl->metas.count; j++) {
                decl->metas.items[j] = decl->metas.items[j + 1];
            }
            decl->metas.count--;
            return;
        }
    }
}

/** Ceiling on how many distinct top-level TASK_DECLs macro_collect_
 *  reachable_tasks tracks. Generous, like VELO_LANG_MACRO_PURITY_MAX_VISITED
 *  (same non-soundness-affecting bound: past it, a legitimately huge helper
 *  call graph just is not FULLY pruned out of the sub-program, which costs
 *  compile time, never correctness). */
#define VELO_LANG_MACRO_REACHABLE_MAX 256
_Static_assert(VELO_LANG_MACRO_REACHABLE_MAX <= TC_NODEPTR_SCRATCH_LEN,
               "tc_nodeptr_push's pool entries are too small");

/* What a task or method binds by name: its parameters and every local its
 * body introduces. An IDENT spelled like one is a value, not a task, so the
 * name-based walks below (reachability, taint) skip it. That is sound because
 * a binder shadows the task across the whole body (locals are function-wide;
 * comprehension variables are renamed before these walks); a lambda's own
 * parameter is not collected and still matches, the permissive direction. Not
 * exempting anything (@c have false) is the safe answer when the set overflows.
 */
typedef struct {
    const velo_ast_node_t *root;
    macro_name_set_t set;
    bool have;
} macro_locals_t;

static void
macro_locals_init(macro_locals_t *l, const velo_ast_node_t *root)
{
    l->root = root;
    l->set.count = 0;
    l->have = root != NULL && macro_collect_binders(root, &l->set);
}

static bool
macro_locals_bind(const macro_locals_t *l, const velo_ast_node_t *ident)
{
    return l->have && ident->kind == VELO_AST_IDENT && ident->text != NULL &&
           (macro_name_set_contains(&l->set, ident->text, ident->text_len) ||
            macro_node_binds_param(l->root, ident->text, ident->text_len));
}

/* BFS one edge: a plain-name (IDENT-callee) CALL, or a bare IDENT standing
 * alone (a task referenced BY VALUE, e.g. passed as a callback:
 * `apply2(inc, 1)`) or a `q.name` reference, called or not — each top-level
 * task it may name is added to @p out (if not already there and there is
 * room). Deliberately
 * does NOT follow a `@name(...)` invocation — that is a VELO_AST_META node,
 * a different KIND entirely, so ordinary code that merely INVOKES a macro
 * (`main`, most often) is never marked reachable by this walk, which is the
 * whole point: the sub-program must never contain code whose own `@`-
 * invocations this independent check cannot resolve (see the S3 commit
 * message for the concrete failure this fixes — cloning `main` wholesale
 * broke on its own `@double_expr(...)` once that macro's `@macro` tag was
 * stripped in the clone). A bare-IDENT match is permissive for a name the
 * walked declaration does not bind itself (macro_locals_t), such as a lambda
 * parameter, so it may pull in more than strictly
 * necessary; over-inclusion here only costs sub-program compile time, never
 * correctness, unlike under-inclusion (an "unknown function"/"unbound name"
 * at the invocation for an ordinary program the user never wrote anything
 * wrong in — review-caught). Names resolve in the walked declaration's
 * own module (macro_named_tasks_init), so `q.name` through a module
 * qualifier is an edge too. Method calls are not tracked
 * here: a struct is cloned wholesale whenever ANY of its declarations are
 * needed (see macro_build_subprogram), which already carries every method
 * along — but a method's OWN call edges still need walking, which is why
 * macro_collect_reachable_tasks seeds this walk from every struct method
 * body too, not just macro roots. */
typedef struct {
    const velo_ast_node_t *program;
    uint16_t mod; /* the module the walked code is written in */
    const velo_ast_node_t **out;
    size_t *nout;
    size_t max;
    macro_locals_t locals;
} macro_mark_reachable_calls_q_t;

static velo_ast_visit_t
macro_mark_reachable_calls_visit(const velo_ast_node_t *node, void *ctx)
{
    const macro_mark_reachable_calls_q_t *q = ctx;
    /* A CALL's callee is visited as its own IDENT/ATTR node. */
    const velo_ast_node_t *ref =
        node->kind == VELO_AST_IDENT || node->kind == VELO_AST_ATTR ? node
                                                                    : NULL;
    if (ref == NULL || macro_locals_bind(&q->locals, ref)) {
        return VELO_AST_VISIT_DESCEND;
    }
    macro_named_tasks_t it;
    macro_named_tasks_init(&it, q->program, q->mod, ref);
    for (const velo_ast_node_t *callee = macro_named_tasks_next(&it);
         callee != NULL; callee = macro_named_tasks_next(&it)) {
        bool seen = false;
        for (size_t i = 0; i < *q->nout; i++) {
            if (q->out[i] == callee) {
                seen = true;
                break;
            }
        }
        if (!seen && *q->nout < q->max) {
            q->out[(*q->nout)++] = callee;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Mark what @p decl's body (a task or a method) reaches, resolved in
 * @p decl's own module. */
static void
macro_mark_reachable_calls(const velo_ast_node_t *program,
                           const velo_ast_node_t *decl,
                           const velo_ast_node_t **out, size_t *nout,
                           size_t max)
{
    macro_mark_reachable_calls_q_t q = {.program = program,
                                        .mod = decl->mod_id,
                                        .out = out,
                                        .nout = nout,
                                        .max = max};
    macro_locals_init(&q.locals, decl);
    (void)velo_ast_visit(decl->b, macro_mark_reachable_calls_visit, &q);
}

static velo_ast_visit_t bad_meta_invocation_visit(const velo_ast_node_t *node,
                                                  void *ctx);

/* The tasks and methods a macro sub-program cannot hold: the ones whose code
 * invokes an `@name(...)` the sub-program's own check cannot resolve (a
 * user's `@template(...)`), and everything that calls one, to a fixpoint. A
 * task is told by declaration (a name resolved in the caller's module
 * scope); a method only by its name as a call's callee (`x.name(...)`), in a
 * module that can reach the method's own: a receiver is typed, not named. */
typedef struct {
    const char *name;
    uint32_t len;
    uint16_t mod; /* the module the tainted task or method is written in */
    /* the tainted top-level task; NULL for a method */
    const velo_ast_node_t *task;
} macro_name_t;

typedef struct {
    const velo_ast_node_t *program;
    uint16_t mod; /* the module the walked code is written in */
    const macro_name_t *names;
    size_t nnames;
    macro_locals_t locals; /* what root binds: a local is no call */
    bool hit;
} macro_taint_q_t;

/* Can code written in module @p from reach something written in module
 * @p to through its own module or a chain of imports (a value's methods
 * travel with it)? A stdlib module never imports the user's, so the user's
 * names do not taint it. */
static bool
macro_mod_sees_within(const velo_ast_node_t *program, uint16_t from,
                      uint16_t to, int depth)
{
    if (from == to) {
        return true;
    }
    if (depth <= 0) {
        return false;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && imp->mod_id == from &&
            macro_mod_sees_within(program, (uint16_t)imp->import_from, to,
                                  depth - 1)) {
            return true;
        }
    }
    return false;
}

static bool
macro_mod_sees(const velo_ast_node_t *program, uint16_t from, uint16_t to)
{
    return macro_mod_sees_within(program, from, to, 8);
}

static velo_ast_visit_t
macro_taint_visit(const velo_ast_node_t *node, void *ctx)
{
    macro_taint_q_t *q = ctx;
    const velo_ast_node_t *bad = NULL;
    if (bad_meta_invocation_visit(node, (void *)&bad) == VELO_AST_VISIT_STOP) {
        q->hit = true;
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->a->kind == VELO_AST_ATTR) {
        /* `x.name(...)`: the receiver is typed, not named, so a method of
         * that name in a module this code reaches may be the callee. */
        for (size_t i = 0; i < q->nnames; i++) {
            if (q->names[i].task == NULL &&
                q->names[i].len == node->a->text_len &&
                memcmp(q->names[i].name, node->a->text, node->a->text_len) ==
                    0 &&
                macro_mod_sees(q->program, q->mod, q->names[i].mod)) {
                q->hit = true;
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    if (node->kind != VELO_AST_IDENT && node->kind != VELO_AST_ATTR) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (macro_locals_bind(&q->locals, node)) {
        return VELO_AST_VISIT_DESCEND;
    }
    macro_named_tasks_t it;
    macro_named_tasks_init(&it, q->program, q->mod, node);
    for (const velo_ast_node_t *callee = macro_named_tasks_next(&it);
         callee != NULL; callee = macro_named_tasks_next(&it)) {
        for (size_t i = 0; i < q->nnames; i++) {
            if (q->names[i].task == callee) {
                q->hit = true;
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does @p node's subtree invoke an unresolvable `@` or mention a name in
 * @p names? */
static bool
macro_node_tainted(const velo_ast_node_t *program, const velo_ast_node_t *node,
                   uint16_t mod, const macro_name_t *names, size_t nnames)
{
    if (node == NULL) {
        return false;
    }
    macro_taint_q_t q = {
        .program = program, .mod = mod, .names = names, .nnames = nnames};
    macro_locals_init(&q.locals, node);
    (void)velo_ast_visit(node, macro_taint_visit, &q);
    return q.hit;
}

/* Fill @p names (room for @p cap) with the tainted names of @p program's
 * user tasks and struct/enum methods (a `@macro` task is never tainted: its
 * own `@` invocation is a real error, reported where it always was);
 * @p taint (@p cap flags) is scratch. Returns the count. A program with no
 * such invocation anywhere gets 0. */
static size_t
macro_collect_tainted(const velo_ast_node_t *program, macro_name_t *names,
                      uint8_t *taint, size_t cap)
{
    size_t n = 0;
    memset(taint, 0, cap);
    bool changed = true;
    while (changed) {
        changed = false;
        size_t c = 0; /* the candidate index, in a fixed walk order */
        for (size_t i = 0; i < program->items.count; i++) {
            const velo_ast_node_t *d = program->items.items[i];
            const velo_ast_node_t *const *cand =
                (const velo_ast_node_t *const *)&program->items.items[i];
            size_t ncand = 1;
            if (d->kind == VELO_AST_STRUCT_DECL ||
                d->kind == VELO_AST_ENUM_DECL) {
                cand = d->b != NULL
                           ? (const velo_ast_node_t *const *)d->b->items.items
                           : NULL;
                ncand = d->b != NULL ? d->b->items.count : 0;
            } else if (d->kind != VELO_AST_TASK_DECL || has_macro_attr(d)) {
                continue;
            }
            for (size_t j = 0; j < ncand && c < cap; j++, c++) {
                if (taint[c] || cand[j]->text == NULL ||
                    !macro_node_tainted(program, cand[j], cand[j]->mod_id,
                                        names, n)) {
                    continue;
                }
                taint[c] = 1;
                changed = true;
                if (n < cap) {
                    names[n++] = (macro_name_t){
                        cand[j]->text, cand[j]->text_len, cand[j]->mod_id,
                        d->kind == VELO_AST_TASK_DECL ? cand[j] : NULL};
                }
            }
        }
    }
    return n;
}

/* Every top-level TASK_DECL the sub-program needs a REAL (non-template)
 * body for: seeded with every PROCEDURAL `@macro` task AND the body of every
 * struct or enum METHOD in @p program that is not tainted (a struct is
 * always cloned wholesale, so whatever ITS methods call must be reachable
 * too, or the sub-program's own check fails with a confusing "unknown
 * function" the user's program never earned; a struct method calling an
 * ordinary top-level task is an entirely common shape), then grown by
 * ordinary CALL/IDENT edges (macro_mark_reachable_calls) to a FIXPOINT: the
 * `for (i=0; i<*nout; i++)` loop re-reads `*nout` on every iteration, so a
 * decl appended while processing decl i is itself processed once the loop
 * reaches it. A TAINTED method (@p tainted, macro_collect_tainted) is not
 * seeded: macro_build_subprogram leaves it out of its struct's clone, so a
 * user's method that reaches a task holding an `@template` never enters the
 * sub-program. Ordinary program code that only ever INVOKES a macro through
 * `@name(...)` (never reached by a CALL/IDENT edge) is never added. */
static void
macro_collect_reachable_tasks(const velo_ast_node_t *program,
                              const velo_ast_node_t **out, size_t *nout,
                              size_t max, const macro_name_t *tainted,
                              size_t ntainted)
{
    *nout = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && has_macro_attr(d) &&
            !macro_task_is_template(d) && *nout < max) {
            out[(*nout)++] = d;
        }
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if ((d->kind != VELO_AST_STRUCT_DECL &&
             d->kind != VELO_AST_ENUM_DECL) ||
            d->b == NULL) {
            continue;
        }
        for (size_t j = 0; j < d->b->items.count; j++) {
            if (!macro_node_tainted(program, d->b->items.items[j],
                                    d->b->items.items[j]->mod_id, tainted,
                                    ntainted)) {
                macro_mark_reachable_calls(program, d->b->items.items[j], out,
                                           nout, max);
            }
        }
    }
    for (size_t i = 0; i < *nout; i++) {
        macro_mark_reachable_calls(program, out[i], out, nout, max);
    }
}

/* Unlink and free the `@name` invocation meta at index @p idx from @p decl's
 * OWN `metas` — a shallow removal (the meta's own subtree is freed; nothing
 * else references it). Two callers: macro_strip_unresolvable_decl_metas
 * (right below) on a sub-program clone, and synthesize_item_macros (macro
 * system S4) on the real, outer struct once its item macro has expanded —
 * both need the SAME "so a later g_attrs-validating scan never sees this
 * invocation again" removal. Mirrors the shallow-removal shape
 * `drop_macro_decls`/`drop_generics` use on `program->items`, applied here to
 * a declaration's `metas` list instead. */
void
item_macro_meta_remove(velo_ast_node_t *decl, size_t idx)
{
    velo_ast_free(decl->metas.items[idx]);
    if (idx + 1 < decl->metas.count) {
        memmove((void *)&decl->metas.items[idx],
                (const void *)&decl->metas.items[idx + 1],
                (decl->metas.count - idx - 1) * sizeof(*decl->metas.items));
    }
    decl->metas.count--;
}

/* Strip every decorator on @p decl (a cloned STRUCT/ENUM/TASK in the macro
 * sub-program, macro_build_subprogram below) that is not a known g_attrs
 * name — an item-macro invocation (macro system S4, widened to
 * tasks) among them. The sub-program is an
 * isolated snapshot built for a PROCEDURAL macro's own code to type-check
 * and compile against; it is never itself expanded (synthesize_item_macros
 * runs only on the OUTER tc->program, never on a sub-program built here),
 * so an item-macro decorator surviving the clone is unresolvable one of two
 * ways — it self-references the very macro being built (whose OWN `@macro`
 * tag is stripped, by the time the sub's typecheck runs, by macro_ensure_
 * subprogram's separate macro_strip_macro_meta pass) or it names some OTHER
 * item macro the outer program has not expanded yet at snapshot time — and
 * the sub's own velo_lang_meta_derives would otherwise reject it as an
 * unknown attribute (review-caught: a struct decorated by the very macro
 * under test failed to build ITS OWN sub-program with exactly that
 * message; TM-S3 review-caught the identical gap for a TASK reachable from
 * a macro's own body, once a task could carry an item-macro decorator at
 * all — this call's own caller below is what closes it for tasks too).
 * Mirrors macro_strip_macro_meta's "strip the trigger, not the declaration"
 * shape, generalized to every name g_attrs does not claim; harmless on a
 * KNOWN name (`@derive`, `@extern`, …), which this leaves untouched. */
static void
macro_strip_unresolvable_decl_metas(velo_ast_node_t *decl)
{
    for (size_t i = decl->metas.count; i-- > 0;) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text != NULL &&
            !velo_lang_meta_attr_known(m->text, m->text_len)) {
            item_macro_meta_remove(decl, i);
        }
    }
}

/* Is @p m the `__eq__` or `__hash__` of a struct? A key type needs both, so
 * the two stand or fall together. */
static bool
macro_is_key_dunder(const velo_ast_node_t *m)
{
    return m->text != NULL &&
           ((m->text_len == 6 && memcmp(m->text, "__eq__", 6) == 0) ||
            (m->text_len == 8 && memcmp(m->text, "__hash__", 8) == 0));
}

/* Record "Type.method" in tc->macro_left_out (a name that does not fit
 * whole is dropped), for the note on a sub-program check that fails. */
static void
macro_note_left_out(tc_t *tc, const velo_ast_node_t *owner,
                    const velo_ast_node_t *m)
{
    size_t used = strlen(tc->macro_left_out);
    int need =
        snprintf(NULL, 0, "%s%.*s.%.*s", used > 0 ? ", " : "",
                 (int)owner->text_len, owner->text, (int)m->text_len, m->text);
    if (need < 0 || used + (size_t)need >= sizeof(tc->macro_left_out)) {
        return;
    }
    (void)snprintf(tc->macro_left_out + used, sizeof(tc->macro_left_out) - used,
                   "%s%.*s.%.*s", used > 0 ? ", " : "", (int)owner->text_len,
                   owner->text, (int)m->text_len, m->text);
}

/* The sentence appended to a failed sub-program check when members were left
 * out: the failure may be a use of one (an operator, a protocol slot, len()),
 * which the message alone does not name. "" when nothing was left out. */
static const char *
macro_left_out_note(const tc_t *tc, char *buf, size_t cap)
{
    if (tc->macro_left_out[0] == '\0') {
        return "";
    }
    (void)snprintf(buf, cap, " (left out: %s)", tc->macro_left_out);
    return buf;
}

/* Leave out of @p clone (a deep copy of @p orig, a struct or enum) each
 * tainted method: a user's `@template` in one is the program's own code,
 * never the macro's. A struct's `__eq__` and `__hash__` go together. */
static void
macro_strip_tainted_members(tc_t *tc, velo_ast_node_t *clone,
                            const velo_ast_node_t *orig,
                            const macro_name_t *tainted, size_t ntainted)
{
    const velo_ast_node_t *program = tc->program;
    if ((clone->kind != VELO_AST_STRUCT_DECL &&
         clone->kind != VELO_AST_ENUM_DECL) ||
        clone->b == NULL || orig->b == NULL) {
        return;
    }
    bool pair = false;
    for (size_t k = 0; k < orig->b->items.count && !pair; k++) {
        const velo_ast_node_t *m = orig->b->items.items[k];
        pair = macro_is_key_dunder(m) &&
               macro_node_tainted(program, m, orig->mod_id, tainted, ntainted);
    }
    size_t keep = 0;
    for (size_t k = 0; k < clone->b->items.count; k++) {
        const velo_ast_node_t *m = orig->b->items.items[k];
        if ((pair && macro_is_key_dunder(m)) ||
            macro_node_tainted(program, m, orig->mod_id, tainted, ntainted)) {
            macro_note_left_out(tc, orig, m);
            velo_ast_free(clone->b->items.items[k]);
        } else {
            clone->b->items.items[keep++] = clone->b->items.items[k];
        }
    }
    clone->b->items.count = keep;
}

/* Build the macro sub-program (docs/macros-design.md DEC-MACRO-8): a private
 * CLONE of every declaration a procedural `@macro` task's own code could
 * need — every non-task declaration (struct/protocol/enum/sum/refine/const;
 * merge_program's own whitelist minus TASK_DECL, loader.c) unconditionally,
 * plus only the REACHABLE top-level tasks (macro_collect_reachable_tasks) —
 * and every IMPORT node. Each clone keeps its `mod_id` and the imports are
 * the import scope (velo_ast_visible_from), so a name in the sub-program
 * resolves in its own module's scope exactly as in the real program, never
 * by what the caller happens to import or declare. Cloning EVERY task
 * unconditionally was tried and is WRONG: ordinary program code (`main`,
 * typically) that merely INVOKES a macro via `@name(...)` would come along
 * too, and the sub-program's own independent check cannot resolve that
 * invocation once the callee's `@macro` tag is stripped (macro_
 * ensure_subprogram, right after this). A TEMPLATE-tier `@macro` task (body
 * `return @quote…`) is never a reachability seed and is never itself
 * reachable by an ordinary CALL edge either (nothing can call it — it holds
 * no real code), so it is never cloned. @p *ast_out receives a malloc'd
 * array (@p *nast entries) of the clones of the `ast` module's own
 * declarations (velo_astvalue_ast_module over the original program): the
 * bridge's curated decls are taken from those only, never
 * from a user's same-named struct; NULL / 0 when the program
 * has no `ast` module (the caller then searches every item). Returns NULL
 * (tc_fail already called) only on allocation failure. */
static velo_ast_node_t *
macro_build_subprogram(tc_t *tc, const velo_ast_node_t *at,
                       const velo_ast_node_t ***ast_out, size_t *nast)
{
    *ast_out = NULL;
    *nast = 0;
    uint16_t ast_mod = 0;
    bool have_ast = velo_astvalue_ast_module(tc->program, &ast_mod);
    velo_ast_node_t *sub = (velo_ast_node_t *)calloc(1, sizeof(*sub));
    if (sub == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    sub->kind = VELO_AST_PROGRAM;
    sub->line = 1;
    sub->col = 1;
    sub->aux = -1;
    /* Borrowed, like merge_program's own "main module's docstring" — the
     * checker requires every module to carry one, and this synthetic
     * program has no source of its own to take one from. */
    sub->doc = tc->program->doc;
    sub->doc_len = tc->program->doc_len;
    /* Borrowed too: the clones keep their module ids, which index it. */
    sub->mod_paths = tc->program->mod_paths;
    sub->nmod_paths = tc->program->nmod_paths;
    /* reachable comes from tc's nodeptr-scratch pool. Popped
     * before every return below. */
    const velo_ast_node_t **reachable = tc_nodeptr_push(tc);
    if (reachable == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        free(sub);
        return NULL;
    }
    size_t nreachable = 0;
    size_t cap = tc->program->items.count;
    size_t ncand = cap;
    for (size_t i = 0; i < cap; i++) {
        const velo_ast_node_t *d = tc->program->items.items[i];
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            ncand += d->b->items.count;
        }
    }
    macro_name_t *tainted = (macro_name_t *)calloc(ncand + 1, sizeof(*tainted));
    uint8_t *taint_scratch = (uint8_t *)calloc(ncand + 1, 1);
    if (tainted == NULL || taint_scratch == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        free(tainted);
        free(taint_scratch);
        tc_nodeptr_pop(tc);
        free(sub);
        return NULL;
    }
    size_t ntainted =
        macro_collect_tainted(tc->program, tainted, taint_scratch, ncand);
    free(taint_scratch);
    macro_collect_reachable_tasks(tc->program, reachable, &nreachable,
                                  VELO_LANG_MACRO_REACHABLE_MAX, tainted,
                                  ntainted);
    velo_ast_node_t **items =
        cap > 0 ? (velo_ast_node_t **)calloc(cap, sizeof(velo_ast_node_t *))
                : NULL;
    const velo_ast_node_t **in_ast =
        have_ast && cap > 0
            ? (const velo_ast_node_t **)calloc(cap, sizeof(*in_ast))
            : NULL;
    size_t nin_ast = 0;
    if (cap > 0 && (items == NULL || (have_ast && in_ast == NULL))) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        free((void *)items);
        free((void *)in_ast);
        free(tainted);
        tc_nodeptr_pop(tc);
        free(sub);
        return NULL;
    }
    size_t n = 0;
    for (size_t i = 0; i < tc->program->items.count; i++) {
        const velo_ast_node_t *d = tc->program->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL && d->kind != VELO_AST_STRUCT_DECL &&
            d->kind != VELO_AST_PROTOCOL_DECL &&
            d->kind != VELO_AST_ENUM_DECL && d->kind != VELO_AST_SUM_DECL &&
            d->kind != VELO_AST_REFINE_DECL && d->kind != VELO_AST_CONST_DECL &&
            d->kind != VELO_AST_IMPORT) {
            continue;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_SUM_DECL) &&
            d->prog_owned && d->op == VELO_TOK_KW_ERROR) {
            /* A checker-minted error type (an ambient struct like
             * TimeoutError, or an `! A | B` union): the subprogram's own
             * check mints it again where needed. A clone would not be
             * prog_owned (a user struct taking a builtin name), and a
             * union's variants would still resolve to the parent's decls. */
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL) {
            bool needed = false;
            for (size_t j = 0; j < nreachable; j++) {
                if (reachable[j] == d) {
                    needed = true;
                    break;
                }
            }
            if (!needed) {
                continue; /* not a macro root, and no macro reaches it by an
                           * ordinary call — leaving it out is what keeps
                           * `main`'s own `@`-invocations out of this clone. */
            }
        }
        velo_ast_node_t *clone = velo_ast_clone(d);
        if (clone == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
            for (size_t j = 0; j < n; j++) {
                velo_ast_free(items[j]);
            }
            free((void *)items);
            free((void *)in_ast);
            free(tainted);
            tc_nodeptr_pop(tc);
            free(sub);
            return NULL;
        }
        if (in_ast != NULL && nin_ast < cap && d->mod_id == ast_mod &&
            d->kind != VELO_AST_IMPORT) {
            in_ast[nin_ast++] = clone;
        }
        macro_strip_tainted_members(tc, clone, d, tainted, ntainted);
        if (clone->kind == VELO_AST_STRUCT_DECL ||
            clone->kind == VELO_AST_ENUM_DECL ||
            clone->kind == VELO_AST_TASK_DECL) {
            /* TASK_DECL joined this condition in before it,
             * a top-level task could never legally carry a non-g_attrs
             * decorator, so this list was complete. Now it can (an item
             * macro decorating a task) — and any such task reachable from a
             * procedural macro's own body is cloned here with its item-
             * macro decorator intact, where nothing ever expands it
             * (review-caught, the task-side twin of this function's own
             * struct/enum finding above). */
            macro_strip_unresolvable_decl_metas(clone);
        }
        items[n++] = clone;
    }
    sub->items.items = items;
    sub->items.count = n;
    sub->items.cap = cap;
    free(tainted);
    tc_nodeptr_pop(tc);
    *ast_out = in_ast;
    *nast = nin_ast;
    return sub;
}

/* Find the first `@name(...)` INVOCATION (a VELO_AST_META node with
 * `flag` set — parser.c's "'(' => an invocation" bit) whose name is not a
 * known g_attrs attribute, anywhere in @p node's subtree. A procedural
 * macro's own body invoking ANOTHER `@macro` this way — one macro calling
 * another as a compile-time expression, not as an ordinary function call —
 * is a real composition DEC-MACRO-7 point 3's allow-list names ("calls to
 * other `@macro` … tasks"), but this slice does not implement it: the
 * invoked macro would need ITS OWN independent check-and-compile before the
 * calling macro's sub-program could reference it, which is a second
 * dimension of the two-tc_t nesting question S3 answers once, not
 * recursively. Ordinary g_attrs forms (`@typeof`, `@sizeof`,
 * `@compile_assert`, …) are unaffected — velo_lang_typecheck_types handles
 * those the normal way inside the sub-program's own check, no special
 * casing needed. Returns the offending node, or NULL. */
static velo_ast_visit_t
bad_meta_invocation_visit(const velo_ast_node_t *node, void *ctx)
{
    if (node->kind == VELO_AST_META && node->flag && node->text != NULL &&
        !velo_lang_meta_attr_known(node->text, node->text_len)) {
        *(const velo_ast_node_t **)ctx = node;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static const velo_ast_node_t *
macro_find_bad_meta_invocation(const velo_ast_node_t *node)
{
    const velo_ast_node_t *found = NULL;
    (void)velo_ast_visit(node, bad_meta_invocation_visit, (void *)&found);
    return found;
}

/* Build, purity-check, type-check, and compile the macro sub-program ONCE
 * per outer typecheck run (docs/macros-design.md DEC-MACRO-8), on the FIRST
 * PROCEDURAL `@macro` invocation this tc meets; every later one reuses it.
 * Caches failure too (macro_subprogram_built without macro_subprogram_ok),
 * so a second invocation after a failed build reports the SAME diagnostic
 * rather than rebuilding (and re-diagnosing) it. */
bool
macro_ensure_subprogram(tc_t *tc, const velo_ast_node_t *at)
{
    if (tc->macro_subprogram_built) {
        if (!tc->macro_subprogram_ok) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "the macro sub-program failed to build earlier in this "
                    "check (see the earlier diagnostic)");
        }
        return tc->macro_subprogram_ok;
    }
    tc->macro_subprogram_built = true;
    const velo_ast_node_t **ast_decls = NULL;
    size_t nast = 0;
    velo_ast_node_t *sub = macro_build_subprogram(tc, at, &ast_decls, &nast);
    if (sub == NULL) {
        return false;
    }
    /* The curated decls from the clones of the `ast` module's OWN
     * declarations: resolved now, while the clone list is the
     * builder's; reported (if missing) where it always was, below. */
    velo_astvalue_decls_t decls = {0};
    bool decls_ok =
        ast_decls != NULL
            ? velo_astvalue_decls_collect_from(ast_decls, nast, &decls)
            : velo_astvalue_decls_collect(sub, &decls);
    free((void *)ast_decls);
    /* NAMED refusal FIRST, before purity or typecheck could otherwise
     * report a confusing "unbound name"/"unknown attribute" for what is
     * really an unsupported composition (see macro_find_bad_meta_
     * invocation's own doc). */
    const velo_ast_node_t *bad_meta = macro_find_bad_meta_invocation(sub);
    if (bad_meta != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a procedural macro's own code invokes '@%.*s(...)' — one "
                "macro invoking another via '@' is not supported yet "
                "(macro system S3); call it as an ordinary function instead "
                "if it is reachable as one",
                (int)bad_meta->text_len, bad_meta->text);
        velo_astvalue_decls_fini(&decls);
        velo_ast_free(sub);
        return false;
    }
    /* Purity NEXT, while every procedural clone still carries `@macro` (the
     * ONLY thing that tells macro_check_purity which tasks are its roots) —
     * and before typecheck could otherwise report a confusing "unbound
     * name"-shaped error for what is really an effects violation. */
    if (!macro_check_purity(tc, sub)) {
        velo_astvalue_decls_fini(&decls);
        velo_ast_free(sub);
        return false;
    }
    for (size_t i = 0; i < sub->items.count; i++) {
        velo_ast_node_t *d = sub->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && has_macro_attr(d)) {
            macro_strip_macro_meta(d);
        }
    }
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc = velo_lang_typecheck_types(sub, &diag, &types);
    if (rc != VELO_SUCCESS) {
        char note[96];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a procedural macro's own code failed to type-check%s: %s",
                macro_left_out_note(tc, note, sizeof(note)), diag.msg);
        velo_lang_typeinfo_free(types);
        velo_astvalue_decls_fini(&decls);
        velo_ast_free(sub);
        return false;
    }
    velo_lang_program_t compiled;
    rc = velo_lang_compile_program(sub, &compiled, &diag);
    if (rc != VELO_SUCCESS) {
        char note[96];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a procedural macro's own code failed to compile%s: %s",
                macro_left_out_note(tc, note, sizeof(note)), diag.msg);
        velo_lang_typeinfo_free(types);
        velo_astvalue_decls_fini(&decls);
        velo_ast_free(sub);
        return false;
    }
    if (!decls_ok) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a procedural macro needs the 'ast' module visible (e.g. "
                "'from ast import *') — its curated declarations were not "
                "found");
        velo_lang_program_free(&compiled);
        velo_lang_typeinfo_free(types);
        velo_astvalue_decls_fini(&decls);
        velo_ast_free(sub);
        return false;
    }
    /* The annotation rule the bridge lays the `ast` structs out by against
     * the checker's, over the compiled sub-program's live-typed layouts:
     * a disagreement is a bridge that would write
     * a field by a kind the macro's own code reads by another. Every build:
     * a few hundred compares, once per sub-program. */
    if (!velo_astvalue_decls_kinds_agree(&decls, &compiled.layouts)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "internal error: the macro bridge's ast layouts disagree "
                "with the checker (gitea #635)");
        velo_astvalue_decls_fini(&decls);
        velo_lang_program_free(&compiled);
        velo_lang_typeinfo_free(types);
        velo_ast_free(sub);
        return false;
    }
    /* Every VM over it refuses what reaches outside the program (vm.h). */
    compiled.compile_time = true;
    tc->macro_subprogram = sub;
    tc->macro_sub_types = types;
    tc->macro_sub_compiled = compiled;
    tc->macro_sub_decls = decls;
    tc->macro_subprogram_ok = true;
    return true;
}

/* Collect every IDENT name appearing anywhere in @p node's subtree into
 * @p out — to gather the names already present in a procedural macro's
 * OWN call-site arguments (macro_expand_procedural), so macro_check_free_
 * refs_reified can tell "the macro echoed one of its own arguments back"
 * (legitimate — that IDENT already resolved correctly at the call site
 * before the macro ever ran) apart from "the macro's code fabricated a
 * fresh reference" (the case DEC-MACRO-5 wants checked). Best-effort: past
 * VELO_LANG_MACRO_MAX_BINDERS distinct names, further ones are silently not
 * exempted (macro_name_set_add's existing full-set behaviour) — the same
 * non-soundness-affecting bound as every other cap in the checker; a program
 * with more than that many distinct argument identifiers just gets a
 * stricter (never a laxer) hygiene check on the extra ones. */
typedef struct {
    macro_name_set_t *out;
} macro_collect_idents_q_t;

static velo_ast_visit_t
macro_collect_idents_visit(const velo_ast_node_t *node, void *ctx)
{
    macro_name_set_t *out = ((macro_collect_idents_q_t *)ctx)->out;
    if (node->kind == VELO_AST_IDENT && node->text != NULL) {
        (void)macro_name_set_add(out, node->text, node->text_len);
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
macro_collect_idents(const velo_ast_node_t *node, macro_name_set_t *out)
{
    macro_collect_idents_q_t q = {out};
    (void)velo_ast_visit(node, macro_collect_idents_visit, &q);
}

/* DEC-MACRO-5's free-reference hygiene for the S3 PROCEDURAL path — the same
 * two checks macro_check_free_refs makes for a template (would-be capture at
 * the call site; not visible from the macro's own defining module), but
 * exempting @p arg_idents (macro_collect_idents over the call's OWN
 * arguments) instead of S2's HOLE exemption: a procedural macro's return
 * value has already been fully COMPUTED by the sub-VM, so there are no
 * textual holes left to match (macro_param_index has nothing to compare
 * against a reified tree) — but reflect/reify can still carry an argument's
 * own identifiers through UNCHANGED (an echoed `Opaque` clone, or a
 * reflected-then-reified `Ident`/`Expr` the macro embedded as-is), and those
 * are not fresh references the macro fabricated; they already resolved
 * correctly at the call site before this macro ever ran. */
typedef struct {
    tc_t *tc;
    const velo_ast_node_t *macro_task;
    const velo_ast_node_t *call;
    const macro_name_set_t *arg_idents;
} reified_refs_walk_t;

static velo_ast_visit_t
macro_check_free_refs_reified_visit(const velo_ast_node_t *node, void *ctx)
{
    const reified_refs_walk_t *w = ctx;
    tc_t *tc = w->tc;
    const velo_ast_node_t *macro_task = w->macro_task;
    const velo_ast_node_t *call = w->call;
    /* `q.name` where q is a module qualifier the macro's own module
     * imported: q names that module, not a declaration. At the call site a
     * local, or a qualifier naming another module, would capture it. */
    const velo_ast_node_t *base = node->kind == VELO_AST_ATTR ? node->a : NULL;
    int want =
        base != NULL && base->kind == VELO_AST_IDENT && base->text != NULL
            ? macro_qualifier_module(tc->program, macro_task->mod_id, base)
            : -1;
    if (want >= 0) {
        int got = macro_qualifier_module(tc->program, tc->cur_mod, base);
        if (got >= 0 && got != want) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' produced '%.*s.%.*s', but '%.*s' names a "
                    "different module where it is called",
                    (int)macro_task->text_len, macro_task->text,
                    (int)base->text_len, base->text, (int)node->text_len,
                    node->text, (int)base->text_len, base->text);
            return VELO_AST_VISIT_STOP;
        }
        if (sym_find(tc, base->text, base->text_len) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' produced a reference to '%.*s', which is "
                    "shadowed by a local of the same name where it is "
                    "called",
                    (int)macro_task->text_len, macro_task->text,
                    (int)base->text_len, base->text);
            return VELO_AST_VISIT_STOP;
        }
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind == VELO_AST_IDENT && node->text != NULL &&
        !velo_ast_callee_is_pinned_builtin(node) &&
        !velo_mangle_contains_sep(node->text, node->text_len) &&
        !macro_name_set_contains(w->arg_idents, node->text, node->text_len)) {
        if (sym_find(tc, node->text, node->text_len) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' produced a reference to '%.*s', which is "
                    "shadowed by a local of the same name where it is "
                    "called",
                    (int)macro_task->text_len, macro_task->text,
                    (int)node->text_len, node->text);
            return VELO_AST_VISIT_STOP;
        }
        const velo_ast_node_t *d =
            find_top_decl(tc, node->text, node->text_len);
        if (d != NULL &&
            !velo_ast_visible_from(tc->program, macro_task->mod_id, d)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' produced a reference to '%.*s', which is "
                    "not visible from the macro's own module — an import "
                    "may be missing there",
                    (int)macro_task->text_len, macro_task->text,
                    (int)node->text_len, node->text);
            return VELO_AST_VISIT_STOP;
        }
        if (macro_ref_is_foreign_module_name(tc, macro_task, node)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    MACRO_MODULE_NAME_MSG ": the caller passes `__name__` as "
                                          "an argument to mean its own",
                    (int)macro_task->text_len, macro_task->text);
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
macro_check_free_refs_reified(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *macro_task,
                              const velo_ast_node_t *call,
                              const macro_name_set_t *arg_idents)
{
    reified_refs_walk_t w = {tc, macro_task, call, arg_idents};
    return !velo_ast_visit(node, macro_check_free_refs_reified_visit, &w);
}

/* Resolve @p arg — the invocation argument bound to a `StructDecl`-typed
 * parameter (macro hardening MHF-S2, docs/macro-hardening-design.md
 * DEC-MHF-1/2) — to the struct declaration it NAMES, or NULL with tc_fail
 * already called. @p argno is 1-based, for the diagnostic.
 *
 * This is the ONE place a `StructDecl` argument is resolved, and it happens
 * in the OUTER checker, at the call site, BEFORE the sub-VM ever runs
 * (DEC-MHF-2) — so `tc->cur_mod` here is already the INVOCATION's own
 * module (whatever module is currently being checked; this function is
 * called only from inside macro_expand_procedural, itself only ever reached
 * from check_expr/check_stmt on the OUTER tree, never re-entered from
 * inside the sub-VM's run — see that function's own doc). That is exactly
 * the scope a plain struct reference or a dotted `mod.Name` one already
 * resolves against everywhere else in the checker (struct_lookup's own
 * `tc->cur_mod` filter), so a
 * macro defined in one module, invoked in a second, naming a struct
 * imported into a third all resolve by the INVOCATION's own visibility,
 * never the macro's — the residual scope risk DEC-MHF-2's own risk note
 * flags, closed by reusing the existing lookups unchanged rather than
 * threading a second module id through.
 *
 * @p arg must be a bare `VELO_AST_IDENT` or a dotted `mod.Name` (an ATTR
 * over an IDENT base — the same shape a dotted struct constructor call
 * uses, `:9188-9189`'s twin); any other expression kind (a call, a literal,
 * a computed subscript) is refused BY NAME rather than mis-resolved.
 *
 * Hygiene first (DEC-MACRO-5's would-be-capture posture applied to a type
 * name): a bare name shadowed by a LOCAL at the use site is never silently
 * resolved past the shadow — checked before struct_lookup even runs. The
 * dotted form gets the SAME posture on its own base: a local named the same
 * as the qualifier (`p.x` where `p` is a `Point` local, not an import) is
 * never read as a module access — `sym_find` on the base is checked BEFORE
 * `module_lookup` even runs, mirroring the dotted-call precedent at
 * `:9188-9189` exactly (review-caught: an earlier version of this function
 * skipped that check, so a shadowed base still resolved as a module and a
 * genuine field-access argument like `p.x` was misdiagnosed as "unknown
 * module 'p'" instead of falling through to the generic not-a-name
 * refusal below).
 *
 * A GENERIC struct (non-empty type params) is admitted, not refused: S4's
 * item-macro decorator (`@my_macro struct Box[T]: ...`) reflects a generic
 * struct's fields today with no special-case guard (verified by a
 * throwaway build — CLAUDE.md's "lift the fence first" step — decorating a
 * `struct Box[T]:` with a procedural item macro that walks `sd.fields`
 * compiles and runs clean), and DEC-MHF-2 says this path must mirror
 * whatever S4 does rather than add a second opinion. A field whose
 * `type_ann` names a type parameter (`T`) reflects exactly as syntactically
 * written, the same as every other field's declared-not-resolved type
 * (`ast.velo`'s own doc on `Field`). This is verified only for a
 * METHODLESS generic: a generic struct that DEFINES METHODS cannot be
 * named by ANY procedural macro today regardless of parameter type
 * (`macro_build_subprogram`'s sub-program clone refuses it — "generic
 * struct 'Box' defines methods but is never used at a concrete
 * instantiation" — for an `Expr`-param macro too), which is pre-existing
 * S3 residue this slice does not touch, not a new narrowing.
 *
 * A dotted `mod.Name` also refuses a PRIVATE struct — `module_member_struct`
 * is not scope-filtered by design, so this checks it explicitly, the same
 * as every other dotted-access site in the checker. */
static const velo_ast_node_t *
macro_resolve_structdecl_arg(tc_t *tc, const velo_ast_node_t *macro_task,
                             const velo_ast_node_t *arg, size_t argno)
{
    const char *name = NULL;
    uint32_t len = 0;
    int mmod = -1;
    if (arg->kind == VELO_AST_IDENT) {
        name = arg->text;
        len = arg->text_len;
    } else if (arg->kind == VELO_AST_ATTR && arg->a != NULL &&
               arg->a->kind == VELO_AST_IDENT &&
               sym_find(tc, arg->a->text, arg->a->text_len) == NULL) {
        mmod = tc_module_base(tc, arg->a);
        if (mmod < 0) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, arg,
                    "argument %zu of macro '%.*s' must name a struct; "
                    "unknown module '%.*s' — did you `import` it?",
                    argno, (int)macro_task->text_len, macro_task->text,
                    (int)arg->a->text_len, arg->a->text);
            return NULL;
        }
        name = arg->text;
        len = arg->text_len;
        /* `module_member_struct` below is NOT scope-filtered — "the dotted
         * path IS the authorization" (its own doc) — so a PRIVATE member is
         * a check every dotted-access caller in the checker makes for itself
         * (the dotted struct-constructor call at `:9192`, the dotted TYPE
         * annotation at `:4582-4587`). A bare name needs no twin of this:
         * struct_lookup's velo_ast_reachable_as already refuses a private
         * decl from outside its own module (ast.c's velo_ast_visible_from).
         */
        if (velo_ast_name_is_private(name, len) &&
            !velo_ast_private_reaches(tc->program, (uint16_t)mmod,
                                      tc->cur_mod)) {
            tc_fail(tc, VELO_ERROR_LANG_NAME, arg,
                    "argument %zu of macro '%.*s': '%.*s' is private to "
                    "module '%.*s'",
                    argno, (int)macro_task->text_len, macro_task->text,
                    (int)len, name, (int)arg->a->text_len, arg->a->text);
            return NULL;
        }
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "argument %zu of macro '%.*s' must be the NAME of a struct "
                "(a bare identifier, or 'module.Name'), not an expression",
                argno, (int)macro_task->text_len, macro_task->text);
        return NULL;
    }
    if (mmod < 0 && sym_find(tc, name, len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "argument %zu of macro '%.*s' must name a struct; '%.*s' is "
                "a local here",
                argno, (int)macro_task->text_len, macro_task->text, (int)len,
                name);
        return NULL;
    }
    const velo_ast_node_t *sd = mmod >= 0
                                    ? module_member_struct(tc, mmod, name, len)
                                    : struct_lookup(tc, name, len);
    if (sd != NULL) {
        return sd;
    }
    const char *kind =
        mmod >= 0
            ? (module_member_enum(tc, mmod, name, len) != NULL  ? "an enum"
               : module_member_sum(tc, mmod, name, len) != NULL ? "a sum type"
               : module_member_protocol(tc, mmod, name, len) != NULL
                   ? "a protocol"
               : module_member_refine(tc, mmod, name, len) != NULL
                   ? "a refinement type"
                   : NULL)
            : (enum_lookup(tc, name, len) != NULL       ? "an enum"
               : sum_lookup(tc, name, len) != NULL      ? "a sum type"
               : protocol_lookup(tc, name, len) != NULL ? "a protocol"
               : refine_lookup(tc, name, len) != NULL   ? "a refinement type"
                                                        : NULL);
    if (kind != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, arg,
                "argument %zu of macro '%.*s' must name a struct; '%.*s' is "
                "%s, not a struct",
                argno, (int)macro_task->text_len, macro_task->text, (int)len,
                name, kind);
        return NULL;
    }
    tc_fail(tc, VELO_ERROR_LANG_NAME, arg,
            "argument %zu of macro '%.*s' names no struct visible here", argno,
            (int)macro_task->text_len, macro_task->text);
    return NULL;
}

/* Reflect ONE macro invocation's BOUND arguments (@p res, from
 * macro_bind_args) into @p args, slot for slot with @p macro_task's own
 * parameter list — so `args[i]` is always parameter `i`, which is what
 * velo_lang_macro_run's "slot 0 is the first parameter" contract requires.
 * Shared by BOTH procedural expanders: macro_expand_procedural
 * (@p first_param 0 — the whole parameter list) and
 * macro_item_expand_procedural (@p first_param 1 — the decorated
 * declaration's own slot 0 is filled by that caller before this runs).
 *
 * Three parameter shapes, and each is decided by the PARAMETER, never by the
 * argument: a `*rest: Expr` VARIADIC takes the surplus positionals as one
 * `List[Expr]` (velo_astvalue_reflect_expr_list — an empty list when none
 * were given, never a missing slot); a `StructDecl`-typed parameter NAMES a
 * struct and is resolved in the outer checker first (MHF-S2, DEC-MHF-1/2 —
 * macro_resolve_structdecl_arg's own doc has the argument); everything else
 * reflects its bound node as an `ast.Expr`. The bound node is the caller's
 * argument OR, when the invocation omitted it, the parameter's own
 * macro-syntax default (macro_syntax_default_param) — reflected HERE, by
 * this same call, which is what makes a bare `@grad` and an explicit
 * `@grad[const=[]]` the same expansion by construction.
 *
 * Returns false having called tc_fail only for a StructDecl resolution
 * failure (which names itself); every other false is an allocation failure
 * the caller reports. @p nargs is set to the parameter count on success. */
bool
macro_reflect_bound_args(tc_t *tc, const velo_ast_node_t *macro_task,
                         const velo_bind_result_t *res, size_t first_param,
                         velo_astvalue_ctx_t *actx,
                         velo_lang_struct_pool_t *spool,
                         velo_lang_list_pool_t *lpool,
                         velo_lang_string_pool_t *strpool,
                         velo_lang_cell_t *args, size_t *nargs)
{
    size_t k = 0; /* the next res->fixed slot: ordinary params precede any
                   * `*rest`, which velo_ast_bind_call states as its own
                   * precondition and check_task enforces. */
    for (size_t i = first_param; i < macro_task->items.count; i++) {
        const velo_ast_node_t *p = macro_task->items.items[i];
        if (p->aux == VELO_AST_PARAM_VARARG) {
            if (!velo_astvalue_reflect_expr_list(
                    actx, &tc->macro_sub_decls, spool, lpool, strpool,
                    res->extra_pos, (size_t)res->nextra_pos, &args[i])) {
                return false;
            }
            continue;
        }
        const velo_ast_node_t *arg = res->fixed[k++];
        if (arg == NULL) {
            return false; /* only an `out` parameter binds NULL, and a macro
                           * parameter is never one — defensive, never a
                           * reachable shape. */
        }
        if (macro_ast_structdecl_type_ok(tc, p->a)) {
            const velo_ast_node_t *sd =
                macro_resolve_structdecl_arg(tc, macro_task, arg, i + 1);
            if (sd == NULL || !velo_astvalue_reflect_structdecl(
                                  actx, &tc->macro_sub_decls, spool, lpool,
                                  strpool, sd, &args[i])) {
                return false;
            }
            continue;
        }
        if (!velo_astvalue_reflect_expr(actx, &tc->macro_sub_decls, spool,
                                        lpool, strpool, arg, &args[i])) {
            return false;
        }
    }
    *nargs = macro_task->items.count;
    return true;
}

/* THE S3 EXPANDER (docs/macros-design.md DEC-MACRO-3/7/8): reflect each
 * invocation argument as-is into an `ast.Expr` value (an uncurated shape
 * reflects as `Opaque` — carried, never fabricated), run the macro's body to
 * completion on a fresh no-park fuel-capped sub-VM (velo_lang_macro_run),
 * reify its returned `ast.Expr`/`ast.Stmt` value into a fresh
 * velo_ast_node_t tree (the SAME `ctx`, so an `Opaque`-wrapped argument the
 * macro merely threads through resolves back to a clone of the ORIGINAL
 * argument node — the procedural tier's hole-fill, achieved through the
 * value layer instead of S2's textual substitution), then apply the SAME
 * hygienic-rename + free-reference discipline the template tier uses before
 * returning it ready to splice. Mirrors macro_expand's contract exactly
 * (NULL on failure, tc->failed set) so expand_macro_expr / try_expand_
 * macro_stmt need not tell the two tiers apart past the call site. */
velo_ast_node_t *
macro_expand_procedural(tc_t *tc, const velo_ast_node_t *call,
                        const velo_ast_node_t *macro_task,
                        const macro_shape_t *shape)
{
    velo_bind_result_t bound;
    if (!macro_ensure_subprogram(tc, call) ||
        !macro_bind_args(tc, call, macro_task, 0, "macro", &bound)) {
        return NULL;
    }
    if (tc->macro_expand_seq >= VELO_LANG_MACRO_MAX_EXPANSIONS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro expansion limit (%d) exceeded — a procedural macro "
                "may be expanding into an invocation of itself without "
                "terminating",
                VELO_LANG_MACRO_MAX_EXPANSIONS);
        return NULL;
    }
    /* No separate over-arity cap: macro_bind_args hands velo_ast_bind_call
     * VELO_AST_BIND_MAX as its own ceiling and it refuses a longer parameter
     * list BY NAME, so `args[]` (VELO_LANG_MACRO_MAX_BINDERS, twice that)
     * cannot be overrun from here. */
    unsigned id = tc->macro_expand_seq++;

    velo_astvalue_ctx_t actx;
    velo_astvalue_ctx_init(&actx);
    actx.owner_program = tc->program;
    actx.cur_mod = tc->cur_mod;
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_lang_cell_t args[VELO_LANG_MACRO_MAX_BINDERS];
    size_t nargs = 0;
    bool ok = macro_reflect_bound_args(tc, macro_task, &bound, 0, &actx, &spool,
                                       &lpool, &strpool, args, &nargs);
    if (!ok) {
        /* A StructDecl-slot resolution failure above already called tc_fail
         * with a named diagnostic at the argument (tc_fail is sticky — see
         * its own doc), so this generic OOM message only ever actually
         * lands for a genuine allocation failure from either reflector. */
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call,
                "out of memory reflecting macro '%.*s's arguments",
                (int)macro_task->text_len, macro_task->text);
        velo_astvalue_ctx_fini(&actx);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        return NULL;
    }

    char namebuf[256];
    int nlen = snprintf(namebuf, sizeof(namebuf), "%.*s",
                        (int)macro_task->text_len, macro_task->text);
    if (nlen < 0 || (size_t)nlen >= sizeof(namebuf)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call, "macro name too long");
        velo_astvalue_ctx_fini(&actx);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        return NULL;
    }
    velo_lang_macro_run_t *run = NULL;
    velo_lang_eval_diag_t rdiag = {0};
    velo_error_code_t rc =
        velo_lang_macro_run(&tc->macro_sub_compiled, namebuf, args, nargs,
                            macro_fuel_for(call, NULL), &run, &rdiag);
    if (rc != VELO_SUCCESS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call, "macro '%.*s': %s",
                (int)macro_task->text_len, macro_task->text, rdiag.msg);
        velo_astvalue_ctx_fini(&actx);
        velo_lang_struct_pool_free(&spool);
        velo_lang_list_pool_free(&lpool);
        velo_lang_string_pool_free(&strpool);
        return NULL;
    }

    velo_lang_cell_t result = velo_lang_macro_run_result(run);
    /* MHF-S1 (docs/macro-hardening-design.md DEC-MHF-5): `fail
     * MacroError(...)` compiles to a plain RETURN (compiler.c) — no VM
     * change needed here — so a fallible macro's failure reaches this point
     * as an ordinary VELO_SUCCESS run whose result VALUE is the MacroError
     * struct. Detected and copied out BEFORE reify (which would otherwise
     * try, and fail, to reify a MacroError as an Expr/Stmt) and BEFORE
     * velo_lang_macro_run_free — `msg` lives in the sub-VM run's own arena,
     * and reading it after free is a use-after-free (the same read-before-
     * free contract `rdiag` above already satisfies for a runtime fault). */
    char macro_errbuf[VELO_ASTVALUE_MACRO_ERROR_MSG_MAX];
    /* Budget against THIS site's own "macro '<name>': " prefix (7 + 3 fixed
     * bytes around the name — see macro_error_msg_budget's doc) so a long
     * macro name cannot silently swallow the "..." truncation below it. */
    bool is_macro_error = velo_astvalue_macro_error_msg(
        &tc->macro_sub_decls, result, velo_lang_macro_run_result_kind(run),
        macro_errbuf, macro_error_msg_budget(10 + macro_task->text_len));
    /* A MacroError that names a position reports there, not at the call;
     * inside an expansion a reflected `pos` is the call site, so not there. */
    velo_ast_node_t err_at = *call;
    bool err_has_pos =
        is_macro_error && call->expanded_from == NULL &&
        velo_astvalue_macro_error_pos(
            &tc->macro_sub_decls, (velo_ast_node_t *)tc->program, result,
            velo_lang_macro_run_result_kind(run), &err_at);
    macro_reify_limit(tc, &actx);
    velo_ast_node_t *root =
        is_macro_error
            ? NULL
            : (shape->is_expr
                   ? velo_astvalue_reify_expr(&actx, &tc->macro_sub_decls,
                                              (velo_ast_node_t *)tc->program,
                                              result, call)
                   : velo_astvalue_reify_stmt(&actx, &tc->macro_sub_decls,
                                              (velo_ast_node_t *)tc->program,
                                              result, call));
    tc->macro_output_bytes += actx.reify_bytes;
    velo_lang_macro_run_free(
        run); /* macro_errbuf/reify above already read the result */
    velo_astvalue_ctx_fini(&actx);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    if (is_macro_error) {
        if (err_has_pos) {
            err_at.expanded_from = NULL;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, err_has_pos ? &err_at : call,
                "macro '%.*s': %s", (int)macro_task->text_len, macro_task->text,
                macro_errbuf);
        return NULL;
    }
    if (root == NULL && actx.reify_err[0] != '\0') {
        /* A refusal that names itself (a malformed literal lexeme):
         * report it, as the item-macro path below does. The buffer is
         * inline in actx, so it outlives velo_astvalue_ctx_fini. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call, "macro '%.*s': %s",
                (int)macro_task->text_len, macro_task->text, actx.reify_err);
        return NULL;
    }
    if (root == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s' returned a value that could not be reified "
                "into %s",
                (int)macro_task->text_len, macro_task->text,
                shape->is_expr ? "an expression" : "a statement");
        return NULL;
    }
    /* A constructed `Attr(Attr(Name("gpu"), "cuda"), "f")` names a package
     * module the way the parser's tree does, so it folds the same way. */
    velo_ast_fold_module_paths(&root, tc->program, tc->cur_mod);
    velo_ast_lower_time_sleep(&root, tc->program, tc->cur_mod);
    /* name this expansion the same way the template tier does.
     * A freshly minted (non-Opaque) node's line/col already anchors on
     * @p call (mint(), astvalue.c) — there is no template text to point at
     * for something the macro's own procedural code CONSTRUCTED, so unlike
     * the template tier this deliberately does not call
     * velo_ast_stamp_position; it only adds the "in expansion of" trail.
     * velo_ast_stamp_expansion still saves each node's (already-final)
     * line/col into tmpl_line/tmpl_col, so node_fail_line/node_fail_col see
     * the same value either way — there is simply no separate template
     * coordinate to prefer here. An Opaque (carried-through) argument node
     * keeps its own real position AND gets tagged, same as every other node
     * here — it is still part of what this call produced, even though it did
     * not originate here. */
    const struct velo_macro_expansion *frame =
        macro_push_expansion_frame(tc, call, macro_task, true);
    if (frame == NULL) {
        velo_ast_free(root);
        return NULL;
    }
    velo_ast_stamp_expansion(root, frame);

    /* HYGIENE, reused from the template tier: rename every
     * binder the CONSTRUCTED tree introduces so it cannot capture (or be
     * captured by) the call site, then refuse a free reference that would
     * silently mis-resolve. No hole-fill pass here — whatever the macro
     * embedded is already final, via the `ctx` reify just consumed.
     *
     * `arg_idents` is collected FIRST and used TWICE: to refuse a
     * constructed binder whose name collides with one already used in the
     * call's own arguments (below), and to exempt an echoed argument
     * identifier from the free-reference check (macro_check_free_refs_
     * reified, after the rename). The refusal is load-bearing, not
     * decorative: unlike S2's template tier (rename runs on the CLONED
     * QUOTATION ALONE, before an argument is ever spliced in), a
     * procedural macro's reified tree already contains any argument the
     * macro echoed BEFORE the rename walk ever runs — rename_occurrences
     * is purely textual, so it cannot tell "the macro's own binder" apart
     * from "an echoed argument that happens to share its name" once both
     * are the same kind of IDENT in the same tree. Silently renaming both
     * is safe; silently renaming NEITHER reintroduces the capture DEC-5
     * exists to prevent (review-caught: `@shadow(tmp)` where the macro
     * itself builds `Let("tmp", ...)` printed 99, the macro's OWN literal,
     * instead of 5, the caller's `tmp` argument). Refusing by name is the
     * safe middle ground until reify carries per-node provenance
     * (argument-derived vs macro-fabricated) — a v1 residue, not silently
     * wrong either way.
     *
     * `frame` is NOT leaked past this point, despite every clang-analyzer
     * false positive below: macro_push_expansion_frame already handed it to
     * velo_ast_pool_macro_frame (ast.c, a DIFFERENT translation unit the
     * analyzer cannot see into), which is where it is owned from here on
     * The analyzer's cross-TU escape analysis
     * cannot follow that hand-off, so it reports every path out of this
     * function from here down as a potential leak of a pointer this
     * function has handed off. */
    // NOLINTNEXTLINE(clang-analyzer-unix.Malloc)
    macro_name_set_t arg_idents = {0};
    for (size_t i = 0; i < call->items.count; i++) {
        macro_collect_idents(call->items.items[i], &arg_idents);
    }
    macro_name_set_t binders = {0};
    if (!macro_collect_binders(root, &binders)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                "macro '%.*s': too many distinct locals in one expansion "
                "(max %d)",
                (int)macro_task->text_len, macro_task->text,
                VELO_LANG_MACRO_MAX_BINDERS);
        velo_ast_free(root);
        return NULL;
    }
    for (size_t i = 0; i < binders.count; i++) {
        const char *name = binders.names[i].text;
        uint32_t len = binders.names[i].len;
        if (macro_name_set_contains(&arg_idents, name, len)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s' constructs a binder named '%.*s', which "
                    "collides with an identifier already used in this "
                    "invocation's own arguments — rename the binder (a "
                    "macro-fabricated name and an echoed argument cannot be "
                    "told apart once built, so this cannot be renamed "
                    "safely)",
                    (int)macro_task->text_len, macro_task->text, (int)len,
                    name);
            velo_ast_free(root);
            return NULL;
        }
        char mangled[128];
        int n = snprintf(mangled, sizeof(mangled),
                         "%.*s" VELO_MANGLE_JOINT_EXPANSION "%u", (int)len,
                         name, id);
        if (n < 0 || (size_t)n >= sizeof(mangled)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, call,
                    "macro '%.*s': local '%.*s' is too long to hygienically "
                    "rename",
                    (int)macro_task->text_len, macro_task->text, (int)len,
                    name);
            velo_ast_free(root);
            return NULL;
        }
        const char *owned = velo_ast_own_text((velo_ast_node_t *)tc->program,
                                              mangled, (size_t)n);
        if (owned == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            velo_ast_free(root);
            return NULL;
        }
        macro_rename_occurrences(root, name, len, owned, (uint32_t)n);
    }
    if (!macro_check_free_refs_reified(tc, root, macro_task, call,
                                       &arg_idents)) {
        velo_ast_free(root);
        return NULL;
    }
    return root;
}
