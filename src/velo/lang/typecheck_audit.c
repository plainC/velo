/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_audit.c
 * @brief The Debug build's unresolved-stamp audit of a recording check
 * (tc_stamp_audit). Split out of typecheck.c; the seam is
 * typecheck_internal.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/text_out.h" /* velo_text_printf (the audit's report) */

#ifndef NDEBUG
/* ---- the unresolved-stamp audit ---------------------------- */

/* qsort/bsearch order for the descriptor arena's pointer set. */
static int
stamp_ptr_cmp(const void *x, const void *y)
{
    uintptr_t a = (uintptr_t)*(const void *const *)x;
    uintptr_t b = (uintptr_t)*(const void *const *)y;
    return a < b ? -1 : (a > b ? 1 : 0);
}

/* Whether recorded descriptor @p d holds an UNRESOLVED position -- `any` or a
 * type variable -- at any depth (container element / key, tuple position,
 * function parameter / return, generic struct argument). */
static bool
stamp_unresolved(const velo_lang_type_t *d, int depth)
{
    if (d == NULL || depth > 64) {
        return false;
    }
    if (d->kind == VELO_LT_ANY || d->kind == VELO_LT_VAR) {
        return true;
    }
    /* A container whose element (a dict's key or value) is UNTYPED -- an
     * empty literal whose element never bound. */
    if ((d->kind == VELO_LT_LIST || d->kind == VELO_LT_SET ||
         d->kind == VELO_LT_CHAN) &&
        d->elem == NULL) {
        return true;
    }
    if (d->kind == VELO_LT_DICT && (d->elem == NULL || d->key == NULL)) {
        return true;
    }
    /* A generic struct named by its ORIGINAL decl with a type argument
     * missing -- a construction whose parameter never bound. */
    if (d->kind == VELO_LT_STRUCT && d->sdecl != NULL &&
        !d->sdecl->mono_clone && velo_ast_decl_is_generic(d->sdecl) &&
        (d->elem == NULL || (d->sdecl->c->items.count > 1 && d->key == NULL))) {
        return true;
    }
    for (uint32_t i = 0; d->elems != NULL && i < d->nelems; i++) {
        if (stamp_unresolved(d->elems[i], depth + 1)) {
            return true;
        }
    }
    return stamp_unresolved(d->elem, depth + 1) ||
           stamp_unresolved(d->key, depth + 1);
}

/* Whether @p n is a container LITERAL (empty or not) or a bare `set()` --
 * a value built in place whose element type nothing outside it can read. A
 * `set` call a user task shadows carries its resolved_decl. */
static bool
stamp_is_literal(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_LIST || n->kind == VELO_AST_DICT ||
           n->kind == VELO_AST_SET || n->kind == VELO_AST_TUPLE ||
           (n->kind == VELO_AST_CALL && n->items.count == 0 &&
            n->resolved_decl == NULL && n->a != NULL &&
            n->a->kind == VELO_AST_IDENT && n->a->text_len == 3 &&
            memcmp(n->a->text, "set", 3) == 0);
}

/* Whether @p n is a call of the BUILTIN `len` / `print` (no user task
 * resolved for it). */
static bool
stamp_is_len_or_print(const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_CALL || n->resolved_decl != NULL || n->a == NULL ||
        n->a->kind != VELO_AST_IDENT) {
        return false;
    }
    const velo_ast_node_t *c = n->a;
    return (c->text_len == 3 && memcmp(c->text, "len", 3) == 0) ||
           (c->text_len == 5 && memcmp(c->text, "print", 5) == 0);
}

/* Walk @p n's subtree; count every node whose rtype was recorded by THIS
 * check (a pointer into @p sorted, the arena's descriptors -- a stamp left by
 * an earlier check of the same tree is not this check's claim) and holds an
 * unresolved position, naming each on stderr. */
static size_t
stamp_audit_walk(const velo_ast_node_t *n, bool lit_ctx,
                 const velo_lang_type_t **sorted, size_t count, int depth)
{
    if (n == NULL || depth > 4096) {
        return 0;
    }
    /* THE ONE EXEMPTION: a literal-only subtree (container literals and
     * bare `set()` all the way down) that is an argument of the builtin
     * `len` / `print` -- `len([])`, `print([[]])`, `len({"a": []})`. Its
     * value flows nowhere else, so no element type can matter, and refusing
     * it would reject a correct program; every other position binds from an
     * expectation or is refused. */
    const bool lit = stamp_is_literal(n);
    const bool exempt = lit_ctx && lit;
    const bool child_ctx = stamp_is_len_or_print(n) || exempt;
    size_t bad = 0;
    if (n->rtype != NULL &&
        bsearch((const void *)&n->rtype, (const void *)sorted, count,
                sizeof *sorted, stamp_ptr_cmp) != NULL &&
        stamp_unresolved(n->rtype, 0) && !exempt) {
        velo_text_printf(
            stderr,
            "velo: checker stamp audit: line %u col %u (node kind %d) "
            "holds an unresolved type (gitea #831)\n",
            n->line, n->col, (int)n->kind);
        bad++;
    }
    /* The callee IDENT (`a`) is no argument. */
    bad += stamp_audit_walk(n->a, false, sorted, count, depth + 1);
    bad += stamp_audit_walk(n->b, child_ctx, sorted, count, depth + 1);
    bad += stamp_audit_walk(n->c, child_ctx, sorted, count, depth + 1);
    for (size_t i = 0; i < n->items.count; i++) {
        bad += stamp_audit_walk(n->items.items[i], child_ctx, sorted, count,
                                depth + 1);
    }
    return bad;
}

/* THE RULE'S BELT: after a clean recording check no stamp a
 * backend reads holds an unresolved type -- an unbound type parameter or a
 * provisional `any` that a later pass (the VM's layout, the native signature
 * registry, an alias's acceptance) would trust. A generic ORIGINAL is skipped
 * (its body is checked per clone; mono drops it from `items`). Debug only. */
size_t
tc_stamp_audit(const velo_ast_node_t *program, const velo_lang_typeinfo_t *ti)
{
    if (ti == NULL || ti->count == 0) {
        return 0;
    }
    const velo_lang_type_t **sorted =
        (const velo_lang_type_t **)malloc(ti->count * sizeof *sorted);
    if (sorted == NULL) {
        return 0;
    }
    memcpy((void *)sorted, (const void *)ti->items, ti->count * sizeof *sorted);
    qsort((void *)sorted, ti->count, sizeof *sorted, stamp_ptr_cmp);
    size_t bad = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if ((d->kind == VELO_AST_TASK_DECL ||
             d->kind == VELO_AST_STRUCT_DECL) &&
            velo_ast_decl_is_generic(d) && !d->mono_clone) {
            continue;
        }
        bad += stamp_audit_walk(d, false, sorted, ti->count, 0);
    }
    free((void *)sorted);
    return bad;
}
#endif
