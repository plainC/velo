/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_meta_fold.c
 * @brief The meta layer's type spelling, the @sizeof storage model and the
 * generic value-argument fold.
 *
 * Spelling a checker type as an annotation, the `@sizeof` record layout and
 * its storage rules, and the constant fold of a generic value argument.
 * The `@` forms that consume them are in typecheck_meta.c.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_fold_int (the one constant fold) */
#include "velo/lang/extern_ffi.h"
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h"
#include "velo/lang/typecheck_shared.h" /* tc_kind_is_shared */

static bool meta_function_arg(tc_t *tc, const velo_ast_node_t *meta,
                              const char *attr, type_t *out);

/* ---- the meta layer's EXPANSION ------------------------------------------
 *
 * `@` marks compile-time evaluation, and these are the forms that evaluate to a
 * piece of the PROGRAM: `@typeof(x)` (a type), `@typename(x)` (its name, as a
 * string), `@has_field(T, "name")` (a bool), and `@if` / `@elif` / `@else` (a
 * choice of statements). All of them are folded away here, and what they
 * produce takes their place — so NO BACKEND EVER SEES ONE. That is the same
 * discipline the top-level actions follow (they never reach `program->items`),
 * and it is what keeps the gate/emitter drift this codebase has been bitten by
 * off the table entirely.
 *
 * THE SEAM: meta.c owns the `@` SURFACE (which attributes exist, their form,
 * their position, their arguments — velo_lang_meta_expr validates all of that).
 * Their MEANING lives here, because it is made of things only the checker has:
 * the static type recorded on an expression, the resolution of a type name, and
 * the equality of two types.
 */

/* A compile-time expression met while a GENERIC body is being checked must
 * decline to fold: the type parameters are abstract at that point, so there is
 * no answer to give. Post-monomorphization this arises in exactly one place —
 * the QUIET return-inference pre-pass, the only pass that still walks a
 * generic task's body (Pass 2 skips generic bodies; a generic struct's methods
 * are never checked abstractly at all). The tc_fail below is a no-op there
 * (quiet suppresses diagnostics) — the load-bearing part is the TRUE return,
 * which stops the caller from splicing a guess (the provisional inference pass
 * must never expand: a guessed arm would be permanent, and wrong whenever a
 * forward reference resolves later). The CLONE folds the expression
 * afterwards, concretely, which is what front-end monomorphization is for. */
bool
fail_if_generic(tc_t *tc, const velo_ast_node_t *at, const char *attr)
{
    if (tc->cur_generic_task == NULL) {
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "'@%s' cannot be used inside a generic body: it is checked once, "
            "with the type parameters abstract, so no type is known here",
            attr);
    return true;
}

/* The type of a compile-time expression's argument. The argument is TYPED,
 * never evaluated: `@typeof(f())` is the return type of `f`, and `f` is not
 * called. */
type_t
meta_arg_type(tc_t *tc, const velo_ast_node_t *meta, const char *attr)
{
    if (fail_if_generic(tc, meta, attr)) {
        return scalar(TY_ANY);
    }
    tc->meta_operand_depth++;
    type_t t = check_expr(tc, meta->items.items[0]);
    tc->meta_operand_depth--;
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    /* A residual TY_ANY means the type is NOT KNOWN HERE — and what that means
     * depends on which pass is asking.
     *
     * In the REAL pass it is the checker giving up on inference, and folding it
     * to the literal type `any` would bake that give-up into the program.
     *
     * In the PROVISIONAL pass it usually means only that the environment is
     * still incomplete — a forward-referenced task's return type has not been
     * inferred yet. That is not an error, it is UNDECIDABLE FOR NOW, and the
     * flag says so, so the caller can decline to guess (see check_block).
     * tc_fail is a no-op under `quiet`, so the one call serves both passes. */
    if (t.kind == TY_ANY) {
        tc->meta_undecidable = true;
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, meta,
            "'@%s' cannot resolve the type of this expression — annotate it "
            "(or the task it comes from)",
            attr);
        return scalar(TY_ANY);
    }
    return t;
}

/* Report a compile-time expression standing in the wrong POSITION: say what
 * the one written IS and where it belongs. @p want is the position's rule —
 * it only shades the message where the fix differs by it. */
void
meta_expr_misplaced(tc_t *tc, const velo_ast_node_t *meta,
                    velo_lang_meta_expr_t got, velo_lang_meta_expr_t want)
{
    /* The CONDITION position asks for the bool-valued kind; every other
     * mismatch is against a type or a value slot. */
    bool in_cond = want == VELO_LANG_META_EXPR_HAS_FIELD ||
                   want == VELO_LANG_META_EXPR_HAS_METHOD;
    switch (got) {
    case VELO_LANG_META_EXPR_TYPEOF:
        if (in_cond) {
            /* A bare `@typeof(x)` standing AS an `@if` condition: the fix is
             * not another position but the comparison it is missing. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@typeof' is a type, not a condition — compare it: "
                    "'@typeof(x) == <type>'");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@typeof' is a type, not a value — it stands where a type "
                    "does (an annotation, or an '@if' condition); for that "
                    "type's NAME as a string, use '@typename'");
        }
        return;
    case VELO_LANG_META_EXPR_FIELD_TYPE:
        if (in_cond) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@field_type' is a type, not a condition — compare it: "
                    "'@field_type(T, \"name\") == <type>'");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@field_type' is a type, not a value — it stands where a "
                    "type does (an annotation, or an '@if' comparison)");
        }
        return;
    case VELO_LANG_META_EXPR_RETURN_TYPE:
        if (in_cond) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@return_type' is a type, not a condition — compare it: "
                    "'@return_type(T) == <type>'");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@return_type' is a type, not a value — it stands where a "
                    "type does (an annotation, or an '@if' comparison)");
        }
        return;
    case VELO_LANG_META_EXPR_TYPENAME:
        if (want == VELO_LANG_META_EXPR_TYPEOF) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@typename' is a string, not a type — a type is what "
                    "'@typeof' yields");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@typename' is a string, not a compile-time condition — "
                    "an '@if' condition folds a '@typeof' comparison or a "
                    "'@has_field' / '@has_method'");
        }
        return;
    case VELO_LANG_META_EXPR_HAS_FIELD:
    case VELO_LANG_META_EXPR_HAS_METHOD:
    case VELO_LANG_META_EXPR_IS_FUNCTION:
    case VELO_LANG_META_EXPR_HAS_SIGNATURE:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@%s' is a bool, not a type — it stands where a value "
                "does (an expression, or an '@if' condition)",
                got == VELO_LANG_META_EXPR_HAS_FIELD     ? "has_field"
                : got == VELO_LANG_META_EXPR_HAS_METHOD  ? "has_method"
                : got == VELO_LANG_META_EXPR_IS_FUNCTION ? "is_function"
                                                         : "has_signature");
        return;
    case VELO_LANG_META_EXPR_FIELD:
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, meta,
            "'@field' is a value, not a type — it reads a struct field, so "
            "it stands where a value does (an expression); for that field's "
            "TYPE, use '@field_type'");
        return;
    case VELO_LANG_META_EXPR_FIELDS:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@fields' is only valid as the iterable of an '@for' — write "
                "'@for f in @fields(T):'");
        return;
    /* The OTHER `@for`-only sequence. Its own wording, not `@fields`': what a
     * reader has in hand here is a sequence of TYPES, and the mistake is
     * almost always standing one where a single type goes. */
    case VELO_LANG_META_EXPR_PARAMETER_TYPES:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@parameter_types' is a sequence of types, not a type — it "
                "is iterated: '@for t in @parameter_types(T)'");
        return;
    case VELO_LANG_META_EXPR_PARAM:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@param' stands only as the whole value of a module-level "
                "const declared int, float, str or bool: 'const N: int = "
                "@param(\"n\", 1000)'");
        return;
    case VELO_LANG_META_EXPR_SIZEOF:
        if (in_cond) {
            /* Standing AS a condition: the fix is not another position but the
             * comparison it is missing — the same shading `@typeof` gets. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@sizeof' is an int, not a condition — compare it: "
                    "'@sizeof(T) == <int>'");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@sizeof' is an int, not a type — it stands where a value "
                    "does (an expression, or an '@if' comparison)");
        }
        return;
    }
}

/* Append to an AST child list, growing geometrically (the parser's list_append,
 * which is private to it). */
bool
ast_items_append(velo_ast_list_t *list, velo_ast_node_t *node)
{
    if (list->count == list->cap) {
        size_t newcap = list->cap == 0 ? 2 : list->cap * 2;
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)list->items, newcap * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            return false;
        }
        list->items = grown;
        list->cap = newcap;
    }
    list->items[list->count++] = node;
    return true;
}

/* Insert @p node at the FRONT of @p list. Grows via ast_items_append (so the
 * capacity check lives in one place), then rotates the just-appended node down
 * to index 0. For splicing a method receiver in as a native call's arg 0. */
bool
ast_items_prepend(velo_ast_list_t *list, velo_ast_node_t *node)
{
    if (!ast_items_append(list, node)) {
        return false;
    }
    velo_ast_node_t *added = list->items[list->count - 1];
    memmove((void *)&list->items[1], (const void *)&list->items[0],
            (list->count - 1) * sizeof(*list->items));
    list->items[0] = added;
    return true;
}

/* Free every node in a synthesized statement list, then the backing array — the
 * error-path cleanup for a partially built `@for` unroll (expand_meta_for),
 * where each collected node is SOLELY owned by the list (its clone shell was
 * already emptied and freed). */
void
ast_list_free(velo_ast_list_t *list)
{
    for (size_t i = 0; i < list->count; i++) {
        velo_ast_free(list->items[i]);
    }
    free((void *)list->items);
    *list = (velo_ast_list_t){0};
}

/* Orphan @p node's argument subtrees onto the PROGRAM and clear its child
 * list, so the node can be REWRITTEN into what it evaluates to. The arguments
 * were TYPED, never evaluated, and are dead the moment the answer is known —
 * but an expanding pass ORPHANS, not frees: recorded rtypes (and any later
 * pass) may still point into a subtree that was expanded away. */
bool
meta_orphan_args(tc_t *tc, velo_ast_node_t *node)
{
    for (size_t i = 0; i < node->items.count; i++) {
        if (!velo_ast_own((velo_ast_node_t *)tc->program,
                          node->items.items[i])) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return false;
        }
    }
    free((void *)node->items.items);
    node->items = (velo_ast_list_t){0};
    return true;
}

/* The name a type is SPELLED with, without its type arguments (`list` for
 * `List[int]`, `Point` for `Point[int]`). Nominal kinds borrow their
 * declaration's lexeme; the rest are the language's own keywords, which are
 * static storage — either way the spelling outlives the AST, exactly as a
 * parsed annotation's borrowed slice does. NULL for a kind that has no
 * annotation spelling. */
const char *
ty_spelling(type_t t, uint32_t *out_len)
{
    if ((t.kind == TY_STRUCT || t.kind == TY_ENUM || t.kind == TY_PROTOCOL ||
         t.kind == TY_SUM) &&
        t.sdecl != NULL) {
        *out_len = t.sdecl->text_len;
        return t.sdecl->text;
    }
    const char *s = NULL;
    switch (t.kind) {
    case TY_INT:
        s = "int";
        break;
    case TY_FLOAT:
        s = "float";
        break;
    case TY_BOOL:
        s = "bool";
        break;
    case TY_CHAR:
        s = "char";
        break;
    case TY_STRING:
        s = "str";
        break;
    case TY_BYTES:
        s = "bytes";
        break;
    case TY_NONE:
        s = "None";
        break;
    case TY_LIST:
        s = "List";
        break;
    case TY_DICT:
        s = "Dict";
        break;
    case TY_SET:
        s = "Set";
        break;
    case TY_SHARED_DICT: /* type_to_annotation adds the `shared` qualifier */
    case TY_SERVED_DICT: /* and the `served` one */
        s = "Dict";
        break;
    case TY_SHARED_SET:
        s = "Set";
        break;
    case TY_SHARED_LIST:
        s = "List";
        break;
    case TY_TUPLE:
        s = "Tuple";
        break;
    case TY_CHAN:
        s = "Chan";
        break;
    case TY_RANGE:
        s = "range";
        break;
    case TY_FILE:
        s = "File";
        break;
    case TY_SOCKET:
        s = "Socket";
        break;
    default:
        /* No annotation spells this kind — a FUTURE (`spawn` yields one, but it
         * cannot be written down), a function type, `any`. The caller turns
         * that into a clean "cannot name this type" error, which is the whole
         * reason this returns NULL rather than inventing a spelling: the
         * rewritten node is an ANNOTATION, and the checker RESOLVES annotations
         * again (the driver checks, then each backend re-checks). A name the
         * resolver does not know would fail on that second pass, with no source
         * position left to blame. */
        return NULL;
    }
    *out_len = (uint32_t)strlen(s);
    return s;
}

/* The ERRUNION_TYPE annotation spelling the error union @p t, or NULL. */
static velo_ast_node_t *
errunion_to_annotation(const tc_t *tc, type_t t, uint32_t line, uint32_t col)
{
    if (t.elem == NULL || t.sdecl == NULL) {
        return NULL;
    }
    velo_ast_node_t *eu = calloc(1, sizeof(*eu));
    if (eu == NULL) {
        return NULL;
    }
    eu->kind = VELO_AST_ERRUNION_TYPE;
    eu->line = line;
    eu->col = col;
    eu->aux = -1;
    eu->a = type_to_annotation(tc, *t.elem, line, col);
    const bool minted =
        t.sdecl->kind == VELO_AST_SUM_DECL && t.sdecl->op == VELO_TOK_KW_ERROR;
    const size_t ne = minted ? t.sdecl->items.count : 1;
    for (size_t i = 0; eu->a != NULL && i < ne; i++) {
        const velo_ast_node_t *ed =
            minted ? t.sdecl->items.items[i]->resolved_decl : t.sdecl;
        velo_ast_node_t *en =
            ed != NULL ? type_to_annotation(tc, struct_type(ed), line, col)
                       : NULL;
        if (en == NULL || !ast_items_append(&eu->items, en)) {
            velo_ast_free(en);
            velo_ast_free(eu);
            return NULL;
        }
    }
    if (eu->a == NULL) {
        velo_ast_free(eu);
        return NULL;
    }
    return eu;
}

/* Build the ANNOTATION that spells @p t. NULL when @p t has no spelling AT ALL
 * — a FUTURE (`spawn` yields one, but nothing can write one down), or `any` —
 * which the caller turns into a clean error rather than emitting a tree that
 * would fail later, on the re-resolution, with no source position left to
 * blame. */
velo_ast_node_t *
type_to_annotation(const tc_t *tc, type_t t, uint32_t line, uint32_t col)
{
    /* A function type is spelled by its SHAPE, not by a name — `(int) -> int` —
     * so it rebuilds as a FUNC_TYPE node (parameters in @c items, the result in
     * @c a), which is exactly what the resolver reads back out. */
    if (t.kind == TY_FUNC) {
        if (t.sig == NULL) {
            return NULL;
        }
        velo_ast_node_t *fn = calloc(1, sizeof(*fn));
        if (fn == NULL) {
            return NULL;
        }
        fn->kind = VELO_AST_FUNC_TYPE;
        fn->line = line;
        fn->col = col;
        fn->aux = t.sig->mut_params != 0 ? (int32_t)t.sig->mut_params : -1;
        fn->ival = t.sig->effects;
        for (int i = 0; i < t.sig->nparams; i++) {
            velo_ast_node_t *p =
                type_to_annotation(tc, t.sig->params[i], line, col);
            if (p == NULL || !ast_items_append(&fn->items, p)) {
                velo_ast_free(p);
                velo_ast_free(fn);
                return NULL;
            }
        }
        fn->a = type_to_annotation(tc, t.sig->ret, line, col);
        if (fn->a == NULL) {
            velo_ast_free(fn);
            return NULL;
        }
        return fn;
    }
    /* `T | None` is spelled by its payload under an OPTIONAL_TYPE node */
    if (t.kind == TY_OPTIONAL) {
        if (t.elem == NULL) {
            return NULL;
        }
        velo_ast_node_t *opt = calloc(1, sizeof(*opt));
        if (opt == NULL) {
            return NULL;
        }
        opt->kind = VELO_AST_OPTIONAL_TYPE;
        opt->line = line;
        opt->col = col;
        opt->a = type_to_annotation(tc, *t.elem, line, col);
        if (opt->a == NULL) {
            velo_ast_free(opt);
            return NULL;
        }
        return opt;
    }
    /* `T ! E1 | E2`: the ok half under an ERRUNION_TYPE node, then each
     * error struct (a minted union's members, in its order). */
    if (t.kind == TY_ERRUNION) {
        return errunion_to_annotation(tc, t, line, col);
    }
    uint32_t len = 0;
    /* A REFINEMENT is spelled by its own NAME, whole: `Pos` is
     * TY_INT with `refine` set, and the base's spelling `int` would drop the
     * fact -- a generic instantiated at `Pos` then had a clone whose `List[T]`
     * parameter read `List[int]` while the argument stayed `List[Pos]`
     * (containers are invariant), and `id(p)` came back a plain int. A
     * refinement carries no type arguments of its own in the spelling: the
     * name resolves back to base + refinement in one step. */
    const velo_ast_node_t *rdecl = t.refine;
    const velo_ast_node_t *named =
        rdecl != NULL ? rdecl
                      : ((t.kind == TY_STRUCT || t.kind == TY_ENUM ||
                          t.kind == TY_PROTOCOL || t.kind == TY_SUM)
                             ? t.sdecl
                             : NULL);
    const char *name = rdecl != NULL ? rdecl->text : ty_spelling(t, &len);
    if (rdecl != NULL) {
        len = rdecl->text_len;
    }
    if (name == NULL) {
        return NULL;
    }
    velo_ast_node_t *n = calloc(1, sizeof(*n));
    if (n == NULL) {
        return NULL;
    }
    n->kind = VELO_AST_TYPE;
    n->line = line;
    n->col = col;
    n->aux = -1;
    n->text = name;
    n->text_len = len;
    n->flag = tc_kind_is_shared(t.kind) || t.kind == TY_SERVED_DICT;
    n->ival = t.kind == TY_SERVED_DICT ? VELO_AST_TYPE_SERVED : 0;
    /* A nominal (struct/enum/protocol/sum) declared in a NON-MAIN module needs
     * its module qualifier, or this annotation would re-resolve BARE — in the
     * clone's module (monomorphization) or the `@typeof` site's module — where
     * the type is not flat-visible, failing as "unknown type". The qualifier
     * carries the module id directly and is marked mono_clone so
     * ty_from_annotation_impl resolves it by id and skips scope: this is a
     * front-end-synthesized, already-authorized reference. A main-module or
     * single-file nominal (mod_id 0) stays bare, so a program with no imports
     * spells exactly as before. Mirrors slice 2g's codegen suffix (which
     * module-qualifies via user_name_parts on the same mod_id != 0 rule). */
    if (named != NULL) {
        const char *mod = NULL;
        uint32_t modlen = 0;
        bool qualified = mod_qualifier(tc, named->mod_id, &mod, &modlen);
        if (!qualified && named->mod_id == 0 &&
            (tc->spell_dest_mod != 0 || tc->cur_mod != 0)) {
            /* A MAIN-module nominal spelled where the annotation resolves in
             * another module: a monomorphization splice into an
             * imported generic's clone (spell_dest_mod), or an `@typeof` /
             * `@field_type` / `@parameter_types` spelled while that clone is
             * checked (cur_mod). Bare, it would re-resolve in that module's
             * scope and be "unknown". Main has no import qualifier; the node
             * resolves by id (import_from), so the text is diagnostic-only,
             * never looked up. */
            mod = "main";
            modlen = 4;
            qualified = true;
        }
        if (qualified) {
            velo_ast_node_t *q = calloc(1, sizeof(*q));
            if (q == NULL) {
                velo_ast_free(n);
                return NULL;
            }
            q->kind = VELO_AST_IDENT;
            q->line = line;
            q->col = col;
            q->aux = -1;
            q->text = mod;
            q->text_len = modlen;
            q->mono_clone = true; /* resolve by id, skip scope (see above) */
            q->import_from = named->mod_id;
            n->a = q;
        }
    }
    if (rdecl != NULL) {
        return n; /* the name alone (see above) */
    }
    /* A tuple writes EVERY position — its arity is part of the type, so the
     * uniform-elem shortcut below would respell `Tuple[int, int]` as the
     * arity-1 `Tuple[int]` and re-resolve to a different type. */
    if (t.kind == TY_TUPLE && t.elems != NULL) {
        for (uint32_t i = 0; i < t.nelems; i++) {
            velo_ast_node_t *arg =
                t.elems[i] != NULL
                    ? type_to_annotation(tc, *t.elems[i], line, col)
                    : NULL;
            if (arg == NULL || !ast_items_append(&n->items, arg)) {
                velo_ast_free(arg);
                velo_ast_free(n);
                return NULL;
            }
        }
        return n;
    }
    /* Type arguments, in the order an ANNOTATION writes them — which is not the
     * order the type stores them in, and the two disagree in OPPOSITE
     * directions:
     *
     *   - `Dict[K, V]` writes the KEY first (`elem` is the value);
     *   - a two-parameter generic struct `Pair[A, B]` keeps A in `elem` and B
     * in `key`, and writes them in that order.
     *
     * This is not cosmetic. The rewritten node is an annotation, and a later
     * pass RESOLVES it again — a struct handed its arguments backwards, or
     * short one, fails there. */
    const type_t *args[2] = {NULL, NULL};
    int nargs = 0;
    if (t.kind == TY_DICT || t.kind == TY_SHARED_DICT ||
        t.kind == TY_SERVED_DICT) {
        args[nargs++] = t.key;
        args[nargs++] = t.elem;
    } else {
        if (t.elem != NULL) {
            args[nargs++] = t.elem;
        }
        if ((t.kind == TY_STRUCT || t.kind == TY_CHAN) && t.key != NULL) {
            /* `Chan[Req, Resp]` writes the REPLY second,
             * as a two-parameter struct writes its B. */
            args[nargs++] = t.key;
        }
    }
    for (int i = 0; i < nargs; i++) {
        velo_ast_node_t *arg = args[i] != NULL
                                   ? type_to_annotation(tc, *args[i], line, col)
                                   : NULL;
        if (arg == NULL || !ast_items_append(&n->items, arg)) {
            velo_ast_free(arg);
            velo_ast_free(n);
            return NULL;
        }
    }
    return n;
}

/* REWRITE @p meta into the annotation that spells @p t — the shared tail of
 * the TYPE-position expressions (`@typeof`, `@field_type`). The backends read
 * a type annotation only through its recorded `rtype`, so leaving a META node
 * here would work — today. It would also leave a compile-time node in the
 * tree that both backends are handed, which is precisely the gate/emitter
 * drift this codebase has been bitten by. So the invariant is EARNED: after
 * the check there is no meta node anywhere, in any position. */
static type_t
meta_spell_type(tc_t *tc, const velo_ast_node_t *meta, type_t t,
                const char *attr)
{
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    /* The provisional inference walk must not rewrite anything: the type it
     * sees may still be widening (see check_block). It only needs the ANSWER.
     */
    if (tc->quiet) {
        return t;
    }
    velo_ast_node_t *spelled = type_to_annotation(tc, t, meta->line, meta->col);
    if (spelled == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                "'@%s' cannot name this type ('%s') — it has no spelling as "
                "an annotation",
                attr, tn(t));
        return scalar(TY_ANY);
    }
    velo_ast_node_t *w = (velo_ast_node_t *)meta;
    if (!meta_orphan_args(tc, w)) {
        velo_ast_free(spelled);
        return scalar(TY_ANY);
    }
    /* Adopt the spelled annotation WHOLE. Not just its text and arguments: the
     * KIND is part of the spelling (a function type is a FUNC_TYPE node, not a
     * named one), and so is `a` (that node's result type). Copying only the
     * pieces a named type happens to use is how the rewrite silently produces a
     * nameless node — which the re-resolution then rejects as `unknown type
     * ''`.
     */
    w->kind = spelled->kind;
    w->items = spelled->items;
    w->a = spelled->a;
    w->text = spelled->text;
    w->text_len = spelled->text_len;
    w->flag = spelled->flag; /* a TYPE's `shared` qualifier, never the META's */
    if (spelled->kind == VELO_AST_FUNC_TYPE) {
        w->aux = spelled->aux;   /* its `mut` positions */
        w->ival = spelled->ival; /* its effects */
    }
    spelled->items = (velo_ast_list_t){0};
    spelled->a = NULL;
    free(spelled); /* a shell now: its children moved onto the rewritten node */
    /* Resolve the spelling as any written annotation is, so a generic
     * struct's instance in it is recorded as a use the monomorphization
     * renames to its clone (else the backends meet the dropped generic's
     * name: "unknown type"). */
    (void)ty_from_annotation(tc, w);
    return t;
}

/* A compile-time expression in a TYPE position — the three that ARE a type:
 * `@typeof(x)` (the static type of an expression), `@field_type(T, "name")`
 * (a field's declared type) and `@return_type(T)` (a function type's return).
 * Every other form is a value or a bool and is reported as misplaced here. */
type_t
meta_type_expr(tc_t *tc, const velo_ast_node_t *meta)
{
    velo_lang_meta_expr_t got;
    velo_lang_eval_diag_t d = {0};
    if (!velo_lang_meta_expr(meta, &got, &d)) {
        tc_fail(tc, d.error, meta, "%s", d.msg);
        return scalar(TY_ANY);
    }
    if (got == VELO_LANG_META_EXPR_TYPEOF) {
        return meta_spell_type(tc, meta, meta_arg_type(tc, meta, "typeof"),
                               "typeof");
    }
    if (got == VELO_LANG_META_EXPR_FIELD_TYPE) {
        return meta_spell_type(tc, meta, meta_field_type_value(tc, meta),
                               "field_type");
    }
    if (got == VELO_LANG_META_EXPR_RETURN_TYPE) {
        type_t f;
        if (!meta_function_arg(tc, meta, "return_type", &f)) {
            return scalar(TY_ANY);
        }
        if (f.kind != TY_FUNC) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@return_type' needs a function type, got %s", tn(f));
            return scalar(TY_ANY);
        }
        if (f.sig == NULL) {
            /* The opaque `Func` has no signature to read. Refusing beats
             * answering `any`: the caller asked a question this type cannot
             * answer, and a silent `any` would spread through inference. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, meta,
                    "'@return_type' of the opaque 'Func' is unknown — it "
                    "carries no signature; annotate the function type "
                    "((int) -> int) to introspect it");
            return scalar(TY_ANY);
        }
        return meta_spell_type(tc, meta, f.sig->ret, "return_type");
    }
    meta_expr_misplaced(tc, meta, got, VELO_LANG_META_EXPR_TYPEOF);
    return scalar(TY_ANY);
}

/* The function type an `@is_function` / `@has_signature` / `@return_type`
 * argument names. Its
 * argument is a TYPE (a name, or a `@typeof(f)`), so it folds through
 * fold_type_expr like `@has_field`'s first argument — NOT through
 * meta_arg_type, which type-checks an ordinary EXPRESSION and is what
 * `@typeof` itself uses. Getting that backwards reports "'@typeof' is a type,
 * not a value" from inside a form whose argument is supposed to be a type. */
static bool
meta_function_arg(tc_t *tc, const velo_ast_node_t *meta, const char *attr,
                  type_t *out)
{
    if (fail_if_generic(tc, meta, attr)) {
        return false;
    }
    if (meta->items.count != 1) {
        /* Unreachable: the attribute's row bounds the arguments at exactly one
         * and check_args ran before velo_lang_meta_expr returned. Guarded so a
         * table/code drift is a clean error rather than an out-of-bounds read
         * — the same guard meta_member_value and fire_action carry. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, meta, "'@%s' takes one type", attr);
        return false;
    }
    char bad[128];
    snprintf(bad, sizeof(bad),
             "'@%s' takes a type: a written one, a function type like "
             "'(int) -> int', or '@typeof(x)' of a value",
             attr);
    return fold_type_expr(tc, meta->items.items[0], out, bad);
}

/* The bool a function-type PREDICATE folds to — `@is_function` (@p need_sig
 * false) or `@has_signature` (true).
 *
 * ONE copy, because each predicate is read by BOTH folders: the expression
 * path and fold_meta_cond, which is a different function (teaching only one is
 * how `@if @is_function(T):` once silently took no arm). Two forms times two
 * folders is four sites for a two-term condition — the shape this file names a
 * predicate for.
 *
 * A type that is not a function at all is FALSE, not an error, for both: that
 * is what lets a generic ask about any `T`. Only the operators that READ a
 * signature refuse. */
bool
meta_function_pred(tc_t *tc, const velo_ast_node_t *meta,
                   velo_lang_meta_expr_t got, bool *out)
{
    /* Derived HERE from the form rather than passed as a bool: the caller then
     * has nothing to get backwards, and the diagnostic name cannot drift from
     * the semantics it describes. */
    const bool need_sig = got == VELO_LANG_META_EXPR_HAS_SIGNATURE;
    const char *attr = need_sig ? "has_signature" : "is_function";
    type_t f;
    if (!meta_function_arg(tc, meta, attr, &f)) {
        return false;
    }
    *out = f.kind == TY_FUNC && (!need_sig || f.sig != NULL);
    return true;
}

/* ---- `@sizeof`: the storage model --------------------------------------- *
 *
 * `@sizeof` is folded in the FRONT END, so both backends read the same number
 * and cannot disagree about it — which means the number cannot be a C
 * `sizeof`: the C compiler that compiles the emitted C is not here. What
 * follows is therefore a MODEL of the storage the C backend lowers a type to,
 * and it is deliberately narrow. It answers for:
 *
 *   - a SCALAR, whose C type is fixed-width by the backend's own spelling
 *     (`int64_t`, `double`, `bool`) or is an `enum`;
 *   - a STRUCT, laid out over its fields by C's rules (each at its own
 *     alignment, the whole rounded to the widest member's).
 *
 * Everything else — a list, a dict, a set, a str, a protocol, a sum, a tuple,
 * a fallible union, a function — is REFUSED rather than guessed. Some are
 * pointers and some are by-value aggregates of runtime structs this model
 * would have to duplicate; a wrong number is worse than no number.
 *
 * The model is not trusted, either: every struct it answers for is recorded on
 * the program (velo_ast_add_size_pin) and the C backend emits a
 * `_Static_assert` for it, so a target whose layout differs FAILS TO COMPILE.
 * That is what keeps a second layout model from silently drifting from the
 * emitter's.
 *
 * Note what `@sizeof` is NOT: a claim about the VM, whose values are boxed. It
 * is a property of the language's storage model, which is the C one. */

/* The size and alignment of a SCALAR, or false if @p t is not one. */
static bool
scalar_storage(type_t t, int64_t *size, int64_t *align)
{
    switch (t.kind) {
    case TY_INT:
    case TY_CHAR:  /* a code point, carried in the same int64_t */
    case TY_FLOAT: /* double */
        *size = 8;
        *align = 8;
        return true;
    case TY_BOOL:
        *size = 1;
        *align = 1;
        return true;
    case TY_ENUM:
        /* A C enum, and the ONE genuinely implementation-defined width in this
         * table: C11 6.7.2.2p4 lets an enumerated type be compatible with
         * `char` or any integer type, and `-fshort-enums` (the arm-none-eabi
         * default, i.e. the VELO_CONFIG_TINY target) makes a small one 1 byte.
         * 4 is what every target this backend has met uses — and because it is
         * a guess rather than a spelling, an enum is PINNED like a struct
         * (sizeof_bytes), so the `_Static_assert` catches a target that
         * disagrees instead of the number quietly being wrong. */
        *size = 4;
        *align = 4;
        if (velo_ast_enum_wide_member(t.sdecl) != NULL) {
            /* a member past C's `int` makes the native enum
             * plain int64_t storage (emit_native_type). */
            *size = 8;
            *align = 8;
        }
        return true;
    default:
        return false;
    }
}

/* The storage of a struct FIELD. A scalar is itself; every by-POINTER kind is
 * a pointer, which is what the emitter declares the member as (see
 * emit_native_type). A by-VALUE aggregate (a protocol/sum cgproto, a tuple, a
 * fallible union, a closure, a range) is refused — modelling those would mean
 * a second copy of a runtime struct's layout.
 *
 * On a refusal @p why receives the clause the caller reports, so the DECISION
 * and its REASON have one home: a caller that composed its own reason could
 * drift from what this actually decided.
 *
 * The `@extern` arm is not a nicety. emit_native_type spells an OPAQUE extern
 * handle BY VALUE (`ImageMeta h;`), not as a pointer — so an 8 here would be a
 * wrong number that the native `_Static_assert` rejects (a valid program made
 * uncompilable, blaming the target) and that the VM carries SILENTLY. */
static bool
field_storage(type_t t, int64_t *size, int64_t *align, const char **why)
{
    if (scalar_storage(t, size, align)) {
        return true;
    }
    if (t.kind == TY_STRUCT && struct_is_extern(t.sdecl)) {
        *why = "an '@extern' struct, which its C header lays out";
        return false;
    }
    switch (t.kind) {
    case TY_STRUCT:
    case TY_STRING:
    case TY_BYTES: /* the same `velo_cgstr *` as a str (DEC-B-1) */
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_FILE:
    case TY_SOCKET:
    case TY_CHAN:
        *size = 8; /* a pointer: `struct velo_user_X *`, `velo_cgstr *`, … */
        *align = 8;
        return true;
    default:
        *why = "a type with no fixed storage size";
        return false;
    }
}

static int64_t
round_up_to(int64_t v, int64_t align)
{
    int64_t rem = v % align;
    return rem == 0 ? v : v + (align - rem);
}

/* The layout of @p sdecl, as C lays a struct out. False when the model
 * declines, with @p why naming which part of the declaration it declined (the
 * message reads "…: <why>").
 *
 * `@align[N]` raises the alignment (and so the size, which C rounds up to it) —
 * the same thing `_Alignas(N)` on the first member does in the emitted C. It
 * can only RAISE: a weaker request is rejected by check_struct_align, which
 * reads @c natural to say so. */
bool
struct_record_layout(tc_t *tc, const velo_ast_node_t *sdecl,
                     struct_layout_t *out, char *why, size_t whysz)
{
    if (struct_is_extern(sdecl)) {
        /* An `@extern` struct — opaque handle or transparent binding — IS a C
         * type declared in a C header, and that header lays it out. What this
         * model could describe is at best the VELO MIRROR of it (a transparent
         * extern's fields do get a `struct velo_user_X` emitted), and the two
         * are exactly what differ: the mirror holds int64 fields where the
         * header holds u32s. The number a programmer means here is the C
         * type's, which is not ours to compute. */
        snprintf(why, whysz,
                 "an '@extern' struct is a C type its header lays "
                 "out");
        return false;
    }
    if (velo_ast_decl_is_generic(sdecl)) {
        snprintf(why, whysz, "a generic struct's layout is not modelled yet");
        return false;
    }
    /* An `@align[N]` raises both, exactly as `_Alignas` does. Malformed is the
     * meta layer's error to report (velo_lang_meta_align, called from
     * check_struct_align); here a bad one simply contributes nothing. */
    uint32_t requested = 0;
    velo_lang_eval_diag_t ad = {0};
    (void)velo_lang_meta_align(sdecl, &requested, &ad);
    if (sdecl->items.count == 0) {
        /* A field-less struct gets a one-byte placeholder member, so that two
         * values keep distinct addresses — see emit_native_struct_def_one. */
        out->natural = 1;
        out->align = requested > 1 ? (int64_t)requested : 1;
        out->size = round_up_to(1, out->align);
        return true;
    }
    int64_t off = 0;
    int64_t maxalign = 1;
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (velo_lang_extern_ann_is_fixed_width(f->a)) {
            /* A FIXED-WIDTH boundary field (`i32`, `f32`) is declared at a C
             * width, not at the velo type it presents as — the one case where
             * a field's storage is not its type's, and it belongs to the C
             * header the `@extern` struct binds to. (A plain `float` is a
             * boundary spelling too, but it IS a double: it lays out as its
             * own type, so it needs no exception here.) */
            snprintf(why, whysz,
                     "field '%.*s' has a fixed-width C type, which the C "
                     "header lays out",
                     (int)f->text_len, f->text);
            return false;
        }
        int64_t fsize = 0;
        int64_t falign = 0;
        type_t ft = tc_field_type(tc, f);
        const char *fwhy = "";
        if (!field_storage(ft, &fsize, &falign, &fwhy)) {
            /* Name the FIELD: the struct is in the message already, and which
             * of its fields stopped the model is what the reader needs. */
            snprintf(why, whysz, "field '%.*s' is %s, %s", (int)f->text_len,
                     f->text, tn(ft), fwhy);
            return false;
        }
        off = round_up_to(off, falign) + fsize;
        if (falign > maxalign) {
            maxalign = falign;
        }
    }
    out->natural = maxalign;
    out->align = (int64_t)requested > maxalign ? (int64_t)requested : maxalign;
    out->size = round_up_to(off, out->align);
    return true;
}

/* The storage size of a value of type @p t, or false having said why not.
 * A struct's answer is RECORDED on the program, so the C backend can assert it
 * against the compiler that lays the struct out for real. */
static bool
sizeof_bytes(tc_t *tc, type_t t, const velo_ast_node_t *at, int64_t *out)
{
    int64_t align = 0;
    if (scalar_storage(t, out, &align)) {
        /* An enum's width is the one guess in the scalar table, so it takes a
         * receipt of its own — a struct CONTAINING one is covered by that
         * struct's assert, but a bare `@sizeof(Color)` would otherwise fold to
         * a number nothing checks. */
        if (t.kind == TY_ENUM && t.sdecl != NULL &&
            !velo_ast_add_size_pin((velo_ast_node_t *)tc->program, t.sdecl,
                                   *out)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
            return false;
        }
        return true;
    }
    if (t.kind == TY_STRUCT && t.sdecl != NULL) {
        /* Long enough that a field's clause — its name and its rendered type —
         * is not cut mid-word; tc_fail's own buffer has the room. */
        char why[192];
        why[0] = '\0';
        struct_layout_t layout = {0};
        if (!struct_record_layout(tc, t.sdecl, &layout, why, sizeof why)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "'@sizeof' does not know the storage size of %s: %s", tn(t),
                    why);
            return false;
        }
        *out = layout.size;
        if (!velo_ast_add_size_pin((velo_ast_node_t *)tc->program, t.sdecl,
                                   *out)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
            return false;
        }
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "'@sizeof' does not know the storage size of %s — it answers for a "
            "scalar (int, float, bool, char, an enum) or a struct",
            tn(t));
    return false;
}

/* `@sizeof`'s argument is a TYPE or an EXPRESSION, and which one was written is
 * decided BEFORE either is resolved: a failing probe cannot be undone here
 * (tc_fail is sticky), so the two are told apart by SHAPE.
 *
 * A bare name is a type unless it names something in scope — `@sizeof(p)` is
 * the variable p, `@sizeof(Point)` is the struct, `@sizeof(int)` is the
 * builtin. A subscript follows its base for the same reason: `xs[0]` reads an
 * element, `List[int]` names a type. Everything else (a call, a member access,
 * an arithmetic expression) is an expression; a `@typeof(…)` or a function type
 * is a type. */
static bool
meta_sizeof_arg_type(tc_t *tc, const velo_ast_node_t *meta, type_t *out)
{
    const velo_ast_node_t *a = meta->items.items[0];
    const velo_ast_node_t *base = a;
    if (base != NULL && base->kind == VELO_AST_INDEX) {
        base = base->a;
    }
    bool is_type = a != NULL &&
                   (a->kind == VELO_AST_META || a->kind == VELO_AST_FUNC_TYPE ||
                    (base != NULL && base->kind == VELO_AST_IDENT &&
                     sym_find(tc, base->text, base->text_len) == NULL &&
                     const_lookup(tc, base->text, base->text_len) == NULL));
    if (is_type) {
        return fold_type_expr(tc, a, out,
                              "'@sizeof' takes a type or an expression");
    }
    *out = meta_arg_type(tc, meta, "sizeof");
    return !tc->failed;
}

/* `@sizeof(T)` / `@sizeof(x)` as a compile-time INT: its value, without
 * rewriting the node (the condition folds are read, not expanded). */
bool
meta_sizeof_value(tc_t *tc, const velo_ast_node_t *meta, int64_t *out)
{
    type_t t;
    if (!meta_sizeof_arg_type(tc, meta, &t)) {
        return false;
    }
    return sizeof_bytes(tc, t, meta, out);
}

/* The comparison operators a compile-time condition folds.
 *
 * ONE COPY, because two would be load-bearing and silently divergent. Its two
 * readers fail DIFFERENTLY when they disagree, and both were measured by
 * deleting the check:
 *
 *   - from fail_meta_size_cmp: `@compile_assert(@sizeof(P) + 1, ...)` reaches
 *     the tail with BOTH sides folding and trips its assertion -- loud.
 *   - from fold_meta_cond's int arm: the same program folds both sides, falls
 *     into the decode switch and returns TRUE with `*out = 8 >= 1` -- silent,
 *     and strictly worse. That switch's `default:` now asserts for this
 *     reason.
 *
 * Note this predicate is the WHITELIST and the decode switch is the DECODER;
 * they were two arms of one switch before the whitelist was named, so keeping
 * them in step is now a maintained invariant rather than a structural one. */
bool
meta_is_cmp_op(velo_token_kind_t op)
{
    return op == VELO_TOK_EQ || op == VELO_TOK_NE || op == VELO_TOK_LT ||
           op == VELO_TOK_LE || op == VELO_TOK_GT || op == VELO_TOK_GE;
}

/* Is @p e a `@sizeof(…)`? A malformed `@` here answers false and is reported by
 * the ordinary path, which has the diagnostic for it. */
bool
meta_is_sizeof(const velo_ast_node_t *e)
{
    velo_lang_meta_expr_t got;
    velo_lang_eval_diag_t d = {0};
    return e != NULL && e->kind == VELO_AST_META &&
           velo_lang_meta_expr(e, &got, &d) &&
           got == VELO_LANG_META_EXPR_SIZEOF;
}

/* try_fold_int's leaf hook: a `@sizeof` IS a constant int expression, so it
 * folds INSIDE the one fold (velo_ast_fold_int) rather than in a layer above.
 * Before this, `@sizeof(H) == 4 + 4` worked (the `@sizeof` was a whole
 * operand, handled by a caller) while `@sizeof(H) * 2 == 16` did NOT (it sits
 * inside arithmetic the fold could not see). The seam was invisible from the
 * language and would be inherited by every refinement predicate
 * that called this directly. */
static velo_ast_fold_t
fold_leaf_sizeof(void *ctx, const velo_ast_node_t *e, int64_t *out)
{
    if (!meta_is_sizeof(e)) {
        return VELO_AST_FOLD_NOT_CONST;
    }
    return meta_sizeof_value((tc_t *)ctx, e, out) ? VELO_AST_FOLD_OK
                                                  : VELO_AST_FOLD_ERROR;
}

/* The checker's view of THE constant fold (velo_ast_fold_int, ast.c,
 * DEC-548-4): the same wrapping arithmetic codegen folds with, plus the
 * `@sizeof` leaf only the checker can answer. */
const_fold_t
try_fold_int(tc_t *tc, const velo_ast_node_t *e, int64_t *out,
             const velo_ast_node_t **bad)
{
    velo_ast_fold_ctx_t fc = {.leaf = fold_leaf_sizeof, .ctx = tc};
    velo_ast_fold_t r = velo_ast_fold_int(e, &fc, out);
    if (fc.bad != NULL) {
        *bad = fc.bad;
    }
    switch (r) {
    case VELO_AST_FOLD_OK:
        return CF_OK;
    case VELO_AST_FOLD_DIV_ZERO:
        return CF_DIV_ZERO;
    case VELO_AST_FOLD_BAD_LITERAL:
        return CF_BAD_LITERAL;
    case VELO_AST_FOLD_ERROR:
        return CF_ERROR;
    case VELO_AST_FOLD_NOT_CONST:
    default:
        return CF_NOT_CONST;
    }
}

/* Report the fault a try_fold_int result names, and say whether it was one.
 *
 * ONE COPY, read by fold_meta_int and by fold_meta_cond's int-comparison arm,
 * so the two cannot drift about which result is a fault or what it is called.
 * CF_OK and CF_NOT_CONST are both "not a fault": the first is a successful
 * fold and the second means "a runtime expression", which each caller answers
 * differently (the comparison arm keeps going; fold_meta_int raises its own
 * "must be a constant int expression"). Passing either is ordinary use, not
 * misuse. */
bool
report_fold_fault(tc_t *tc, const_fold_t cf, const velo_ast_node_t *bad)
{
    switch (cf) {
    case CF_ERROR:
        /* The `@` form reported as it folded; nothing to add. */
        return true;
    case CF_DIV_ZERO:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, bad,
                "division by zero in a compile-time expression");
        return true;
    case CF_BAD_LITERAL:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, bad, "invalid integer literal");
        return true;
    case CF_OK:
    case CF_NOT_CONST:
        /* Enumerated rather than left to a `default:`, so -Wswitch forces a
         * decision on any const_fold_t member added later instead of silently
         * classing it as "not a fault". */
        return false;
    }
    return false;
}

/* THE `@`-AWARE ENTRY POINT for a compile-time int, and now a thin wrapper
 * around try_fold_int rather than a second layer on top of it.
 *
 * It adds no `@sizeof` arm of its own, which would make the "ONE
 * evaluator" two: try_fold_int sees literal arithmetic, this a bare
 * `@sizeof`, and nothing a `@sizeof` INSIDE arithmetic. try_fold_int folds
 * `@` forms itself, so all this adds is the DIAGNOSTIC for a value that
 * does not fold -- which is the only thing a wrapper should add.
 *
 * Refinement predicates call this, not try_fold_int, when they
 * want the failure reported; they call try_fold_int when a non-constant is a
 * legitimate answer. Both see exactly the same set of foldable forms. */
static bool
fold_meta_int(tc_t *tc, const velo_ast_node_t *e, int64_t *out)
{
    if (e == NULL) {
        return false;
    }
    const velo_ast_node_t *bad = e;
    const_fold_t cf = try_fold_int(tc, e, out, &bad);
    if (cf == CF_OK) {
        return true;
    }
    /* THROUGH TODAY'S ONLY CALLER, `cf` is never a fault here:
     * fail_meta_size_cmp reaches this only after fold_meta_cond's
     * int-comparison arm declined, and that arm returns on every fault itself
     * -- so CF_DIV_ZERO, CF_BAD_LITERAL and CF_ERROR cannot arrive. Verified by
     * a marker census across
     * test_lang_{meta,typecheck,eval,vm,parity,loader,codegen}: only CF_OK and
     * CF_NOT_CONST ever fire. Kept live rather than trimmed because this is the
     * entry point refinement predicates call, and they WILL reach
     * them; said out loud because an arm no test can reach is a liability
     * exactly while it looks covered. */
    if (report_fold_fault(tc, cf, bad)) {
        return false;
    }
    /* CF_NOT_CONST: a runtime expression where a constant was required. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
            "a '@sizeof' comparison folds at compile time: the other side "
            "must be a constant int expression or another '@sizeof'");
    return false;
}

/* A generic VALUE argument's fold: the ONE evaluator with the
 * FAULTS reported — division by zero, an unrepresentable literal, a failing `@`
 * form — and "not a constant" left SILENT, because naming the parameter is the
 * whole content of that message and only the caller knows it. A sibling of
 * fold_meta_int, not a second layer: both are thin wrappers over try_fold_int
 * and see exactly the same set of foldable forms. */
bool
fold_generic_value_arg(tc_t *tc, const velo_ast_node_t *e, int64_t *out)
{
    const velo_ast_node_t *bad = e;
    /* A bool-valued ROOT is not an int constant: `Array[F64,
     * True]` must stay refused though the fold now yields 0/1 for it. */
    if (velo_ast_is_bool_form(e)) {
        return false;
    }
    const_fold_t cf = try_fold_int(tc, e, out, &bad);
    if (cf == CF_OK) {
        return true;
    }
    (void)report_fold_fault(tc, cf, bad);
    return false;
}

/* A `@sizeof` comparison that the int-comparison arm DECLINED — so this
 * reports, and never decides.
 *
 * It does not fold the comparison itself; it cannot be reached with anything
 * left to fold: try_fold_int folds `@sizeof`, so the
 * int-comparison arm in fold_meta_cond takes every comparison whose sides BOTH
 * fold and returns before this is called. Reaching here therefore means one of
 * exactly two things, and both are errors:
 *
 *   - the operator is not a comparison (`@compile_assert(@sizeof(H) + 1, …)`),
 *     which gets its own message because "must fold" would be misleading
 *     advice for an expression that folds perfectly well and simply is not a
 *     condition; or
 *   - a side does not fold, which fold_meta_int names precisely.
 *
 * Keeping the old decide-tail would have left a dead switch whose absence no
 * test could detect. */
bool
fail_meta_size_cmp(tc_t *tc, const velo_ast_node_t *e)
{
    if (!meta_is_cmp_op(e->op)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
                "'@sizeof' is an int, and a compile-time condition compares it "
                "('==', '!=', '<', '<=', '>', '>=')");
        return false;
    }
    int64_t v = 0;
    /* One of these MUST fail -- the caller only reaches this after the
     * int-comparison arm declined. Evaluate both so the message names the side
     * that actually did not fold. */
    bool a_ok = fold_meta_int(tc, e->a, &v);
    bool b_ok = fold_meta_int(tc, e->b, &v);
    bool both = a_ok && b_ok;
    /* ASSERT FIRST on the saved predicate, THEN fail -- this file's documented
     * ordering, and an explicit check rather than an assert ALONE because an
     * assert compiles out under NDEBUG.
     *
     * A Release miss would not cost "a missing message". Returning false is how
     * fold_meta_cond says "the fold reported why", and its `@compile_assert`
     * caller then gives up SILENTLY. MODELLED by a reviewer: with nothing
     * reported here, `@compile_assert(@sizeof(H) == n(), "boom")` compiled and
     * ran, exit 0 -- a compile-time assertion that silently checks nothing,
     * which is the defect this whole family of gates exists to prevent. */
    assert(!both && "both sides folded: the int-comparison arm should have "
                    "taken this");
    if (both) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
                "internal: a '@sizeof' comparison folded but was not decided");
    }
    return false;
}
