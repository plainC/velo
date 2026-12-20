/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_acomp.c
 * @brief Checker: a list comprehension that fills an `Array` binding.
 *
 * `[mut ]r: Array[F] = [E for v in it]` is rewritten, before the binding is
 * checked, into a pre-sized buffer filled in index order
 * (docs/auto-parallel-design.md section 6):
 *
 *     <a0> = a ...                     # range's arguments, evaluated once
 *     <cnt>: int = len(range(<a0>, ...))   # or len(xs)
 *     mut <buf>: Array[F] = Array[F](<cnt>)
 *     mut <k>: int = 0
 *     for v in range(<a0>, ...):       # or xs
 *         <buf>[<k>] = E
 *         <k> = <k> + 1
 *     if <k> != <cnt>: fault(...)     # the element resized the List
 *     [mut ]r: Array[F] = <buf>
 *
 * No list is built and nothing is copied, and both backends lower only
 * ordinary statements. The loop binds the comprehension's own variable,
 * which the parser already spelled apart from every other name
 * (comp_scope_binder), so a `for` leaking it into the task is harmless.
 * A three-argument range is counted by a loop over it.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

#define ACOMP_SIZED_FIX                                                        \
    "an Array comprehension needs a sized iterable (range(...), a List or "    \
    "a rank-1 Array): its buffer is allocated before the first element"

/* Is @p rt the annotation `Array[<format>]`, `Array[<format>, <length>]` or
 * `Tensor[<format>, [<shape>]]` (unqualified, no `device=`)?
 * acomp_target_length decides whether its type is one a comprehension
 * fills. */
static bool
acomp_array_annotation(const velo_ast_node_t *rt)
{
    if (rt == NULL || rt->kind != VELO_AST_TYPE || rt->a != NULL ||
        rt->items.count == 0 || rt->items.items[0]->text == NULL) {
        return false;
    }
    if (rt->text_len == 5 && memcmp(rt->text, "Array", 5) == 0) {
        return rt->items.count == 1 ||
               (rt->items.count == 2 &&
                rt->items.items[1]->kind != VELO_AST_KWARG);
    }
    return rt->text_len == 6 && memcmp(rt->text, "Tensor", 6) == 0 &&
           rt->items.count == 2 && rt->items.items[1]->kind == VELO_AST_LIST;
}

bool
acomp_let_shape(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_LET && acomp_array_annotation(st->a) &&
           st->b != NULL && st->b->kind == VELO_AST_COMPREHENSION &&
           st->b->aux == VELO_AST_COMP_LIST && !st->b->flag;
}

/* Is @p e a list comprehension of one `for` and no `if`? */
static bool
acomp_map_comp(const velo_ast_node_t *e)
{
    return e != NULL && e->kind == VELO_AST_COMPREHENSION &&
           e->aux == VELO_AST_COMP_LIST && !e->flag && e->items.count == 0 &&
           e->ival == 0;
}

/* Is @p rt the annotation `List[T]` (unqualified, one argument)? */
static bool
acomp_list_annotation(const velo_ast_node_t *rt)
{
    return rt != NULL && rt->kind == VELO_AST_TYPE && rt->a == NULL &&
           rt->text_len == 4 && memcmp(rt->text, "List", 4) == 0 &&
           rt->items.count == 1;
}

velo_ast_node_t *
acomp_list_shape(const velo_ast_node_t *st)
{
    if (st->kind == VELO_AST_LET && st->text != NULL &&
        (st->a == NULL || acomp_list_annotation(st->a)) &&
        acomp_map_comp(st->b)) {
        return st->b;
    }
    if (st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
        st->a != NULL && st->a->kind == VELO_AST_IDENT &&
        acomp_map_comp(st->b)) {
        return st->b;
    }
    if (st->kind == VELO_AST_RETURN && acomp_map_comp(st->a)) {
        return st->a;
    }
    return NULL;
}

/* The spelling of the List element kind @p elem (int, float or bool). */
static const char *
acomp_elem_name(velo_lang_type_kind_t elem)
{
    return elem == VELO_LT_FLOAT  ? "float"
           : elem == VELO_LT_BOOL ? "bool"
                                  : "int";
}

/* Does the List the statement @p st binds or assigns take a List of
 * @p elem as it is? An annotation or an existing binding of another element
 * type converts each element, which the in-place fill does not. */
static bool
acomp_list_target_ok(tc_t *tc, const velo_ast_node_t *st,
                     velo_lang_type_kind_t elem)
{
    const char *want = acomp_elem_name(elem);
    if (st->kind == VELO_AST_LET && st->a != NULL) {
        const velo_ast_node_t *et = st->a->items.items[0];
        return et->kind == VELO_AST_TYPE && et->a == NULL &&
               et->items.count == 0 && et->text_len == strlen(want) &&
               memcmp(et->text, want, et->text_len) == 0;
    }
    if (st->kind == VELO_AST_ASSIGN) {
        const sym_t *t = sym_find(tc, st->a->text, st->a->text_len);
        if (t == NULL) {
            return true; /* the first assignment declares it */
        }
        const type_t *e = t->flow.ty.elem;
        ty_kind_t k = elem == VELO_LT_FLOAT  ? TY_FLOAT
                      : elem == VELO_LT_BOOL ? TY_BOOL
                                             : TY_INT;
        return t->flow.ty.kind == TY_LIST && e != NULL && e->kind == k;
    }
    return true;
}

const char *
acomp_mint(tc_t *tc, const char *prefix, unsigned seq, uint32_t *len)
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

bool
acomp_is_range(tc_t *tc, const velo_ast_node_t *it)
{
    if (it->kind != VELO_AST_CALL || it->a == NULL ||
        it->a->kind != VELO_AST_IDENT || it->a->text_len != 5 ||
        memcmp(it->a->text, "range", 5) != 0 || it->items.count < 1 ||
        it->items.count > 3 || sym_find(tc, "range", 5) != NULL) {
        return false;
    }
    for (size_t k = 0; k < it->items.count; k++) {
        if (it->items.items[k]->kind == VELO_AST_KWARG) {
            return false;
        }
    }
    return true;
}

/* Insert @p node into @p block before index @p at; frees it on OOM. */
static bool
acomp_insert(velo_ast_node_t *block, size_t at, velo_ast_node_t *node)
{
    if (node == NULL) {
        return false;
    }
    if (!ast_items_append(&block->items, node)) {
        velo_ast_free(node);
        return false;
    }
    for (size_t i = block->items.count - 1; i > at; i--) {
        block->items.items[i] = block->items.items[i - 1];
    }
    block->items.items[at] = node;
    return true;
}

/* An unannotated immutable `<name> = <init>`. */
static velo_ast_node_t *
acomp_bind(const velo_ast_node_t *at, const char *name, uint32_t len,
           velo_ast_node_t *init)
{
    velo_ast_node_t *n =
        init != NULL ? derive_named(VELO_AST_LET, at, name, len) : NULL;
    if (n == NULL) {
        velo_ast_free(init);
        return NULL;
    }
    n->b = init;
    return n;
}

/* `range(<a0>, ...)` over the minted argument names @p args. */
static velo_ast_node_t *
acomp_range_call(const velo_ast_node_t *at, const char *const *args,
                 const uint32_t *lens, size_t nargs)
{
    velo_ast_node_t *call =
        derive_builtin_call(at, "range", 5, derive_ident(at, args[0], lens[0]));
    for (size_t k = 1; call != NULL && k < nargs; k++) {
        velo_ast_node_t *arg = derive_ident(at, args[k], lens[k]);
        if (arg == NULL || !ast_items_append(&call->items, arg)) {
            velo_ast_free(arg);
            velo_ast_free(call);
            return NULL;
        }
    }
    return call;
}

/* Is @p it the local acomp_bind_iterable minted? */
static bool
acomp_minted_iterable(const velo_ast_node_t *it)
{
    static const char pfx[] = "acit" VELO_MANGLE_JOINT_INTERNAL;
    return it->kind == VELO_AST_IDENT && it->text_len > sizeof pfx - 1 &&
           memcmp(it->text, pfx, sizeof pfx - 1) == 0;
}

const velo_ast_node_t *
acomp_fill_element(const velo_ast_node_t *loop)
{
    static const char pfx[] = "acbuf" VELO_MANGLE_JOINT_INTERNAL;
    if (loop == NULL || loop->kind != VELO_AST_FOR || loop->c == NULL ||
        loop->c->kind != VELO_AST_BLOCK || loop->c->items.count == 0) {
        return NULL;
    }
    const velo_ast_node_t *store = loop->c->items.items[0];
    const velo_ast_node_t *t = store->kind == VELO_AST_ASSIGN ? store->a : NULL;
    const velo_ast_node_t *buf =
        t != NULL && t->kind == VELO_AST_INDEX ? t->a : NULL;
    return buf != NULL && buf->kind == VELO_AST_IDENT &&
                   buf->text_len > sizeof pfx - 1 &&
                   memcmp(buf->text, pfx, sizeof pfx - 1) == 0
               ? store->b
               : NULL;
}

/* Is the outermost call of the checked expression @p src a generator call?
 * 1 yes, 0 no, -1 not decidable here. Read only after @p src was checked:
 * a CALL then carries its resolved task. */
static int
acomp_top_call_generator(tc_t *tc, const velo_ast_node_t *src)
{
    if (src->kind != VELO_AST_CALL || src->a == NULL) {
        return -1;
    }
    const velo_ast_node_t *decl = src->resolved_decl;
    const velo_ast_node_t *callee = src->a;
    if (decl == NULL && callee->kind == VELO_AST_IDENT &&
        sym_find(tc, callee->text, callee->text_len) == NULL) {
        const tc_sig_t *sig = sig_lookup(tc, callee->text, callee->text_len);
        decl = sig != NULL ? sig->decl : NULL;
        if (decl == NULL) {
            return 0; /* a builtin */
        }
    }
    if (decl == NULL && callee->kind == VELO_AST_ATTR && callee->a != NULL &&
        callee->a->kind == VELO_AST_IDENT) {
        const sym_t *r = sym_find(tc, callee->a->text, callee->a->text_len);
        if (r != NULL && r->flow.ty.kind == TY_STRUCT &&
            r->flow.ty.sdecl != NULL) {
            decl =
                method_lookup(r->flow.ty.sdecl, callee->text, callee->text_len);
        } else if (r != NULL) {
            return 0; /* a container's builtin method */
        }
    }
    return decl == NULL ? -1 : decl->is_generator ? 1 : 0;
}

/* Bind the iterable @p comp->c (neither a `range` call nor a local) to a
 * minted local before @p idx, and read the local instead. The block walk then
 * checks the binding and comes back to the comprehension, whose iterable
 * now has a recorded type. */
static bool
acomp_bind_iterable(tc_t *tc, velo_ast_node_t *block, size_t idx,
                    velo_ast_node_t *comp, unsigned seq)
{
    uint32_t len = 0;
    const char *name = acomp_mint(tc, "acit", seq, &len);
    velo_ast_node_t *ident =
        name != NULL ? derive_ident(comp, name, len) : NULL;
    if (ident == NULL) {
        return false;
    }
    velo_ast_node_t *it = comp->c;
    comp->c = ident;
    /* On failure the binding freed `it`; the comprehension keeps `ident`. */
    return acomp_insert(block, idx,
                        acomp_bind(block->items.items[idx], name, len, it));
}

/* The loop body `<buf>[<k>] = E; <k> = <k> + 1`, consuming @p elem. */
static velo_ast_node_t *
acomp_body(tc_t *tc, const velo_ast_node_t *at, velo_ast_node_t *elem,
           const char *buf, uint32_t buf_len, const char *k, uint32_t k_len)
{
    velo_ast_node_t *store =
        derive_assign(at,
                      derive_index(at, derive_ident(at, buf, buf_len),
                                   derive_ident(at, k, k_len)),
                      elem);
    velo_ast_node_t *step =
        derive_assign(at, derive_ident(at, k, k_len),
                      derive_bin(at, VELO_TOK_PLUS, derive_ident(at, k, k_len),
                                 derive_int(tc, at, 1)));
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
    if (store == NULL || step == NULL || body == NULL) {
        velo_ast_free(store);
        velo_ast_free(step);
        velo_ast_free(body);
        return NULL;
    }
    if (!derive_stmt(body, store)) { /* frees store */
        velo_ast_free(step);
        velo_ast_free(body);
        return NULL;
    }
    if (!derive_stmt(body, step)) { /* frees step */
        velo_ast_free(body);
        return NULL;
    }
    return body;
}

/* `for <z> in range(<a0>, <a1>, <a2>): <cnt> = <cnt> + 1`. */
static velo_ast_node_t *
acomp_count_loop(tc_t *tc, const velo_ast_node_t *at, const char *z,
                 uint32_t z_len, const char *cnt, uint32_t cnt_len,
                 const char *const *args, const uint32_t *arg_lens)
{
    velo_ast_node_t *step = derive_assign(
        at, derive_ident(at, cnt, cnt_len),
        derive_bin(at, VELO_TOK_PLUS, derive_ident(at, cnt, cnt_len),
                   derive_int(tc, at, 1)));
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
    velo_ast_node_t *iter = acomp_range_call(at, args, arg_lens, 3);
    velo_ast_node_t *loop = derive_node(VELO_AST_FOR, at);
    if (step == NULL || body == NULL || iter == NULL || loop == NULL) {
        velo_ast_free(step);
        velo_ast_free(body);
        velo_ast_free(iter);
        velo_ast_free(loop);
        return NULL;
    }
    if (!derive_stmt(body, step)) { /* frees step */
        velo_ast_free(body);
        velo_ast_free(iter);
        velo_ast_free(loop);
        return NULL;
    }
    loop->text = z;
    loop->text_len = z_len;
    loop->b = iter;
    loop->c = body;
    return loop;
}

/* `if <lhs> != <rhs>: fault(<msg>)`, consuming @p lhs and @p rhs; NULL on
 * OOM. */
static velo_ast_node_t *
acomp_fault_unless_eq(tc_t *tc, const velo_ast_node_t *at, velo_ast_node_t *lhs,
                      velo_ast_node_t *rhs, const char *msg, size_t msg_len)
{
    velo_ast_node_t *cond = derive_bin(at, VELO_TOK_NE, lhs, rhs);
    velo_ast_node_t *call = derive_builtin_call(
        at, "fault", 5, derive_string(tc, at, msg, msg_len));
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, at);
    if (cond == NULL || call == NULL || body == NULL) {
        velo_ast_free(call);
        velo_ast_free(body);
        velo_ast_free(cond);
        return NULL;
    }
    if (!derive_stmt(body, derive_expr_stmt(at, call))) {
        velo_ast_free(body);
        velo_ast_free(cond);
        return NULL;
    }
    return derive_if(at, cond, body, NULL, false);
}

/* `if <k> != <cnt>: fault(...)`: an element that grew or shrank the List
 * it iterates would leave the buffer short or overrun it. */
static velo_ast_node_t *
acomp_size_check(tc_t *tc, const velo_ast_node_t *at, const char *k,
                 uint32_t k_len, const char *cnt, uint32_t cnt_len)
{
    static const char msg[] =
        "an Array comprehension's iterable changed size while it ran";
    return acomp_fault_unless_eq(tc, at, derive_ident(at, k, k_len),
                                 derive_ident(at, cnt, cnt_len), msg,
                                 sizeof msg - 1);
}

/* The static length of the binding @p st's target, 0 for a dynamic
 * `Array[F]`; false (tc_fail'd) for a type no comprehension fills: a rank
 * above 1 or a device (a const-generic clone's length is static). */
static bool
acomp_target_length(tc_t *tc, const velo_ast_node_t *st, int64_t *len)
{
    type_t t = ty_from_annotation(tc, st->a);
    if (tc->failed) {
        return false;
    }
    if (t.kind != TY_ARRAY || t.ndim != 1 || t.device != 0 ||
        t.dimvars != NULL ||
        (t.dims[0] < 0 && t.dims[0] != VELO_LT_ARRAY_DYNAMIC)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, st->b,
                "an Array comprehension fills a rank-1 host Array: "
                "`Array[<format>]`, `Array[<format>, n]` or "
                "`Tensor[<format>, [n]]`");
        return false;
    }
    *len = t.dims[0] < 0 ? 0 : t.dims[0];
    return true;
}

/* The element count of `range(...)` @p it when every argument folds to a
 * constant and the step is not zero; false otherwise. */
static bool
acomp_range_folds(tc_t *tc, const velo_ast_node_t *it, int64_t *count)
{
    int64_t v[3] = {0, 0, 1};
    const size_t n = it->items.count;
    for (size_t k = 0; k < n; k++) {
        if (!fold_generic_value_arg(tc, it->items.items[k],
                                    &v[n == 1 ? 1 : k])) {
            return false;
        }
    }
    const int64_t start = v[0];
    const int64_t stop = v[1];
    const int64_t step = v[2];
    if (step == 0) {
        return false;
    }
    uint64_t span = 0;
    uint64_t stride = 0;
    if (step > 0 && stop > start) {
        span = (uint64_t)stop - (uint64_t)start;
        stride = (uint64_t)step;
    } else if (step < 0 && start > stop) {
        span = (uint64_t)start - (uint64_t)stop;
        stride = (uint64_t)0 - (uint64_t)step;
    }
    *count = stride == 0 ? 0 : (int64_t)(span / stride + (span % stride != 0));
    return true;
}

/* `if <cnt> != <len>: fault(...)`, ahead of the buffer of static length
 * @p len: a count that does not fold is held to it at run time. */
static velo_ast_node_t *
acomp_length_check(tc_t *tc, const velo_ast_node_t *at, const char *cnt,
                   uint32_t cnt_len, int64_t len)
{
    static const char msg[] = "an Array comprehension's element count is not "
                              "its target's length";
    return acomp_fault_unless_eq(tc, at, derive_ident(at, cnt, cnt_len),
                                 derive_int(tc, at, len), msg, sizeof msg - 1);
}

/* The annotation `Array[<fmt>]`, the chunk task's buffer parameter; NULL on
 * OOM. */
static velo_ast_node_t *
acomp_dynamic_array_type(const velo_ast_node_t *at, const velo_ast_node_t *fmt)
{
    velo_ast_node_t *t = derive_named(VELO_AST_TYPE, at, "Array", 5);
    velo_ast_node_t *f =
        derive_named(VELO_AST_TYPE, at, fmt->text, fmt->text_len);
    if (t == NULL || f == NULL || !ast_items_append(&t->items, f)) {
        velo_ast_free(t);
        velo_ast_free(f);
        return NULL;
    }
    return t;
}

/* The par_fill description of a fill into @p buf of annotation
 * @p out_type over a range (@p src NULL: its minted @p args) or the
 * container @p src of type @p src_ty. */
static par_fill_t
acomp_par_fill(const velo_ast_node_t *out_type, const char *buf,
               uint32_t buf_len, const char *cnt, uint32_t cnt_len,
               const char *const args[3], const uint32_t arg_lens[3],
               size_t nargs, const velo_ast_node_t *src, const type_t *src_ty)
{
    par_fill_t f = {.buf = buf,
                    .buf_len = buf_len,
                    .out_type = out_type,
                    .cnt = cnt,
                    .cnt_len = cnt_len};
    if (src != NULL) {
        f.src = src->text;
        f.src_len = src->text_len;
        f.src_ty = *src_ty;
        return f;
    }
    if (nargs >= 2) {
        f.start = args[0];
        f.start_len = arg_lens[0];
    }
    if (nargs == 3) {
        f.step = args[2];
        f.step_len = arg_lens[2];
    }
    return f;
}

/* Bind a range's arguments (@p it, when @p range) to minted locals
 * inserted at *@p at in @p block, each evaluated once (the count and the
 * iterable both read them), and build the count statements: `<cnt>: int =
 * len(...)`, or for a three-argument range `mut <cnt>: int = 0` and
 * @p count_loop counting over it (`len` of a range whose step is a variable
 * does not lower natively). false on OOM (tc_fail'd). */
static bool
acomp_count(tc_t *tc, velo_ast_node_t *block, size_t *at,
            const velo_ast_node_t *st, velo_ast_node_t *it, bool range,
            unsigned seq, const char *cnt, uint32_t cnt_len,
            const char *args[3], uint32_t arg_lens[3],
            velo_ast_node_t **cnt_let, velo_ast_node_t **count_loop)
{
    size_t nargs = range && it->items.count <= 3 ? it->items.count : 0;
    for (size_t a = 0; a < nargs; a++) {
        char pfx[24];
        (void)snprintf(pfx, sizeof pfx, "acr%zu", a);
        args[a] = acomp_mint(tc, pfx, seq, &arg_lens[a]);
        velo_ast_node_t *arg = it->items.items[a];
        if (args[a] == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, it, "out of memory");
            return false;
        }
        it->items.items[a] = NULL; /* the binding owns it, even on failure */
        if (!acomp_insert(block, *at,
                          acomp_bind(st, args[a], arg_lens[a], arg))) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, it, "out of memory");
            return false;
        }
        (*at)++;
    }
    *count_loop = NULL;
    if (nargs == 3) {
        uint32_t z_len = 0;
        const char *z = acomp_mint(tc, "acz", seq, &z_len);
        *cnt_let = derive_let(st, cnt, cnt_len,
                              derive_named(VELO_AST_TYPE, st, "int", 3),
                              derive_int(tc, st, 0), true);
        *count_loop = z != NULL ? acomp_count_loop(tc, st, z, z_len, cnt,
                                                   cnt_len, args, arg_lens)
                                : NULL;
    } else {
        velo_ast_node_t *count_of =
            range ? acomp_range_call(st, args, arg_lens, nargs)
                  : derive_ident(st, it->text, it->text_len);
        *cnt_let = derive_let(
            st, cnt, cnt_len, derive_named(VELO_AST_TYPE, st, "int", 3),
            derive_builtin_call(st, "len", 3, count_of), false);
    }
    if (*cnt_let == NULL || (nargs == 3 && *count_loop == NULL)) {
        velo_ast_free(*cnt_let);
        velo_ast_free(*count_loop);
        *cnt_let = NULL;
        *count_loop = NULL;
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, it, "out of memory");
        return false;
    }
    return true;
}

acomp_outcome_t
desugar_array_comprehension(tc_t *tc, velo_ast_node_t *block, size_t idx)
{
    velo_ast_node_t *st = block->items.items[idx];
    velo_ast_node_t *comp = st->b;
    if (comp->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, comp,
                "an Array comprehension cannot filter with `if`: its buffer "
                "is allocated before the first element; build a List");
        return ACOMP_FAILED;
    }
    if (comp->ival != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, comp,
                "an Array comprehension takes one loop variable; unpack the "
                "element inside the expression");
        return ACOMP_FAILED;
    }
    int64_t fixed = 0;
    if (!acomp_target_length(tc, st, &fixed)) {
        return ACOMP_FAILED;
    }
    unsigned seq = tc->acomp_seq;
    velo_ast_node_t *it = comp->c;
    bool range = acomp_is_range(tc, it);
    const sym_t *s = !range && it->kind == VELO_AST_IDENT
                         ? sym_find(tc, it->text, it->text_len)
                         : NULL;
    if (!range && s == NULL) {
        tc->acomp_seq++;
        if (!acomp_bind_iterable(tc, block, idx, comp, seq)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
            return ACOMP_FAILED;
        }
        /* The binding's check notes any generator call in it
         * (tc_comp_note_call); read when the walk comes back. */
        tc->comp_src_gen = false;
        return ACOMP_SPLICED;
    }
    if (!range && acomp_minted_iterable(it) && tc->comp_src_gen) {
        /* The binding just checked is the item before this one. A generator
         * call at its top collects its List before the first element, where
         * a List comprehension interleaves them; one nested in another call
         * (`sorted(gen())`) is that call's argument, already a List. */
        const velo_ast_node_t *bound =
            idx > 0 ? block->items.items[idx - 1] : NULL;
        int gen = bound != NULL && bound->kind == VELO_AST_LET &&
                          bound->b != NULL && bound->text_len == it->text_len &&
                          memcmp(bound->text, it->text, it->text_len) == 0
                      ? acomp_top_call_generator(tc, bound->b)
                      : -1;
        if (gen != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, comp,
                    "an Array comprehension cannot iterate a generator: its "
                    "buffer is sized before the first element; collect the "
                    "List first");
            return ACOMP_FAILED;
        }
    }
    if (!range) {
        const type_t *ty = &s->flow.ty;
        if (!(ty->kind == TY_LIST || (ty->kind == TY_ARRAY && ty->ndim == 1))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, it, ACOMP_SIZED_FIX);
            return ACOMP_FAILED;
        }
    }
    /* A target of static length: a count that folds is held to it here,
     * any other by a check before the buffer is made. */
    int64_t folded = -1;
    if (fixed > 0 && range && !acomp_range_folds(tc, it, &folded)) {
        if (tc->failed) {
            return ACOMP_FAILED;
        }
        folded = -1;
    }
    if (folded >= 0 && folded != fixed) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, comp,
                "an Array comprehension over this range makes %lld "
                "element(s); its target holds %lld",
                (long long)folded, (long long)fixed);
        return ACOMP_FAILED;
    }
    tc->acomp_seq++;

    uint32_t cnt_len = 0;
    uint32_t buf_len = 0;
    uint32_t k_len = 0;
    const char *cnt = acomp_mint(tc, "accnt", seq, &cnt_len);
    const char *buf = acomp_mint(tc, "acbuf", seq, &buf_len);
    const char *k = acomp_mint(tc, "ack", seq, &k_len);
    if (cnt == NULL || buf == NULL || k == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        return ACOMP_FAILED;
    }

    const char *args[3] = {NULL, NULL, NULL};
    uint32_t arg_lens[3] = {0, 0, 0};
    size_t nargs = range && it->items.count <= 3 ? it->items.count : 0;
    size_t at = idx;
    const bool counted = nargs == 3;
    velo_ast_node_t *cnt_let = NULL;
    velo_ast_node_t *count_loop = NULL;
    if (!acomp_count(tc, block, &at, st, it, range, seq, cnt, cnt_len, args,
                     arg_lens, &cnt_let, &count_loop)) {
        return ACOMP_FAILED;
    }
    velo_ast_node_t *iter = range ? acomp_range_call(st, args, arg_lens, nargs)
                                  : derive_ident(st, it->text, it->text_len);

    /* `Array[F](<cnt>)`, or `Array[F, <len>]()` for a static length (the
     * one type `Tensor[F, [<len>]]` also names), the constructor pinned to
     * the builtin. */
    const velo_ast_node_t *fmt = st->a->items.items[0];
    velo_ast_node_t *ctor_id = derive_ident(st, "Array", 5);
    if (ctor_id != NULL) {
        velo_ast_pin_builtin_callee(ctor_id);
    }
    velo_ast_node_t *callee =
        derive_index(st, ctor_id, derive_ident(st, fmt->text, fmt->text_len));
    velo_ast_node_t *alloc =
        callee != NULL ? derive_node(VELO_AST_CALL, st) : NULL;
    velo_ast_node_t *size_arg =
        fixed > 0 ? derive_int(tc, st, fixed) : derive_ident(st, cnt, cnt_len);
    if (alloc == NULL || size_arg == NULL ||
        !ast_items_append(fixed > 0 ? &callee->items : &alloc->items,
                          size_arg)) {
        velo_ast_free(callee);
        velo_ast_free(alloc);
        velo_ast_free(size_arg);
        alloc = NULL;
    } else {
        alloc->a = callee;
    }
    velo_ast_node_t *buf_let =
        derive_let(st, buf, buf_len, velo_ast_clone(st->a), alloc, true);
    velo_ast_node_t *len_check =
        fixed > 0 && folded < 0
            ? acomp_length_check(tc, st, cnt, cnt_len, fixed)
            : NULL;
    const bool checked = fixed > 0 && folded < 0;
    /* An eligible comprehension fills through the chunk task
     * (typecheck_derive_par.c): no counter, no loop, no size check (its
     * element touches nothing, so it cannot resize the List it reads). The
     * task takes the buffer as an `Array[F]`, which a static length
     * passes. */
    velo_ast_node_t *par_call = NULL;
    if (tc_par_seed_eligible(tc, st)) {
        velo_ast_node_t *out_type = acomp_dynamic_array_type(st, fmt);
        if (out_type != NULL) {
            par_fill_t f = acomp_par_fill(
                out_type, buf, buf_len, cnt, cnt_len, args, arg_lens, nargs,
                range ? NULL : it, range ? NULL : &s->flow.ty);
            par_call = par_fill_call(tc, st, comp, &f, seq);
            velo_ast_free(out_type);
        } else {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        }
        if (tc->failed) {
            velo_ast_free(iter);
            velo_ast_free(cnt_let);
            velo_ast_free(count_loop);
            velo_ast_free(len_check);
            velo_ast_free(buf_let);
            return ACOMP_FAILED;
        }
    }
    if (par_call != NULL) {
        velo_ast_free(iter);
        velo_ast_node_t *value = derive_ident(st, buf, buf_len);
        velo_ast_node_t *call_st = derive_expr_stmt(st, par_call);
        velo_ast_node_t *pstmts[] = {cnt_let, count_loop, len_check, buf_let,
                                     call_st};
        const size_t np = sizeof pstmts / sizeof pstmts[0];
        bool pok = value != NULL && cnt_let != NULL && buf_let != NULL &&
                   call_st != NULL && (count_loop != NULL) == counted &&
                   (len_check != NULL) == checked;
        for (size_t s = 0; s < np; s++) {
            if (!pok) {
                velo_ast_free(pstmts[s]);
            } else if (pstmts[s] != NULL &&
                       !acomp_insert(block, at, pstmts[s])) {
                for (size_t r = s + 1; r < np; r++) {
                    velo_ast_free(pstmts[r]);
                }
                pok = false;
                break;
            } else if (pstmts[s] != NULL) {
                at++;
            }
        }
        if (!pok) {
            velo_ast_free(value);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
            return ACOMP_FAILED;
        }
        st->b = value;
        tc_retire_node(tc, comp);
        return ACOMP_SPLICED;
    }
    velo_ast_node_t *k_let =
        derive_let(st, k, k_len, derive_named(VELO_AST_TYPE, st, "int", 3),
                   derive_int(tc, st, 0), true);

    /* The element; the parser already gave the comprehension's variable a
     * spelling of its own, so the loop binds that same name. */
    velo_ast_node_t *elem = comp->a;
    comp->a = NULL;
    velo_ast_node_t *body = acomp_body(tc, st, elem, buf, buf_len, k, k_len);
    velo_ast_node_t *loop =
        body != NULL && iter != NULL ? derive_node(VELO_AST_FOR, st) : NULL;
    if (loop == NULL) {
        velo_ast_free(body);
        velo_ast_free(iter);
    } else {
        loop->text = comp->text;
        loop->text_len = comp->text_len;
        loop->b = iter;
        loop->c = body;
    }
    velo_ast_node_t *value = derive_ident(st, buf, buf_len);
    velo_ast_node_t *size_check =
        acomp_size_check(tc, st, k, k_len, cnt, cnt_len);
    velo_ast_node_t *stmts[] = {cnt_let, count_loop, len_check, buf_let,
                                k_let,   loop,       size_check};
    const size_t nstmts = sizeof stmts / sizeof stmts[0];
    bool ok = value != NULL && cnt_let != NULL &&
              (count_loop != NULL) == counted && (len_check != NULL) == checked;
    for (size_t s = 3; s < nstmts; s++) {
        if (stmts[s] == NULL) { /* the count loop and check may be absent */
            ok = false;
        }
    }
    if (!ok) {
        for (size_t r = 0; r < nstmts; r++) {
            velo_ast_free(stmts[r]);
        }
        velo_ast_free(value);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        return ACOMP_FAILED;
    }
    for (size_t s = 0; s < nstmts; s++) {
        if (stmts[s] == NULL) {
            continue;
        }
        if (!acomp_insert(block, at, stmts[s])) {
            /* acomp_insert freed this one; free the rest */
            for (size_t r = s + 1; r < nstmts; r++) {
                velo_ast_free(stmts[r]);
            }
            velo_ast_free(value);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
            return ACOMP_FAILED;
        }
        at++;
    }
    /* The comprehension's parts now live in the new statements: retire its
     * shell (a recorded type may still point at it). */
    st->b = value;
    tc_retire_node(tc, comp);
    return ACOMP_SPLICED;
}

/* `[<zero>] * <cnt>` and its annotation `List[<elem>]`: the List a
 * parallel fill writes in place. */
static velo_ast_node_t *
acomp_zero_list(const velo_ast_node_t *at, velo_lang_type_kind_t elem,
                const char *cnt, uint32_t cnt_len, velo_ast_node_t **type)
{
    const char *tname = acomp_elem_name(elem);
    velo_ast_node_t *zero =
        elem == VELO_LT_FLOAT  ? derive_named(VELO_AST_FLOAT, at, "0.0", 3)
        : elem == VELO_LT_BOOL ? derive_node(VELO_AST_BOOL, at)
                               : derive_named(VELO_AST_INT, at, "0", 1);
    velo_ast_node_t *lit = derive_node(VELO_AST_LIST, at);
    if (zero == NULL || lit == NULL || !ast_items_append(&lit->items, zero)) {
        velo_ast_free(zero);
        velo_ast_free(lit);
        return NULL;
    }
    *type = derive_list_type(
        at, "List",
        derive_named(VELO_AST_TYPE, at, tname, (uint32_t)strlen(tname)));
    velo_ast_node_t *rep =
        derive_bin(at, VELO_TOK_STAR, lit, derive_ident(at, cnt, cnt_len));
    if (*type == NULL || rep == NULL) {
        velo_ast_free(*type);
        velo_ast_free(rep);
        *type = NULL;
        return NULL;
    }
    return rep;
}

acomp_outcome_t
desugar_list_comprehension(tc_t *tc, velo_ast_node_t *block, size_t idx,
                           velo_lang_type_kind_t elem)
{
    velo_ast_node_t *st = block->items.items[idx];
    velo_ast_node_t *comp = acomp_list_shape(st);
    /* A comprehension nested in the element stays where the native hoist
     * lowers it (the statement the program wrote): in the chunk task it
     * would sit inside an expression, which the C gate declines. */
    if (comp == NULL || !acomp_list_target_ok(tc, st, elem) ||
        par_elem_has_comprehension(comp) ||
        !par_captures_shared(tc, st, comp)) {
        return ACOMP_KEPT;
    }
    unsigned seq = tc->acomp_seq;
    velo_ast_node_t *it = comp->c;
    bool range = acomp_is_range(tc, it);
    const sym_t *s = !range && it->kind == VELO_AST_IDENT
                         ? sym_find(tc, it->text, it->text_len)
                         : NULL;
    if (!range && s == NULL) {
        /* Bound once, as the comprehension evaluates it; the walk comes
         * back here with a local it can share. */
        tc->acomp_seq++;
        if (!acomp_bind_iterable(tc, block, idx, comp, seq)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
            return ACOMP_FAILED;
        }
        return ACOMP_SPLICED;
    }
    if (!range && !par_type_shared(&s->flow.ty)) {
        return ACOMP_KEPT;
    }
    const type_t src_ty = range ? (type_t){0} : s->flow.ty;
    tc->acomp_seq++;
    uint32_t cnt_len = 0;
    uint32_t buf_len = 0;
    const char *cnt = acomp_mint(tc, "accnt", seq, &cnt_len);
    const char *buf = acomp_mint(tc, "acbuf", seq, &buf_len);
    if (cnt == NULL || buf == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        return ACOMP_FAILED;
    }
    const char *args[3] = {NULL, NULL, NULL};
    uint32_t arg_lens[3] = {0, 0, 0};
    size_t nargs = range && it->items.count <= 3 ? it->items.count : 0;
    size_t at = idx;
    velo_ast_node_t *cnt_let = NULL;
    velo_ast_node_t *count_loop = NULL;
    if (!acomp_count(tc, block, &at, st, it, range, seq, cnt, cnt_len, args,
                     arg_lens, &cnt_let, &count_loop)) {
        return ACOMP_FAILED;
    }
    velo_ast_node_t *type = NULL;
    velo_ast_node_t *init = acomp_zero_list(st, elem, cnt, cnt_len, &type);
    velo_ast_node_t *buf_let =
        init != NULL ? derive_let(st, buf, buf_len, type, init, true) : NULL;
    velo_ast_node_t *call = NULL;
    if (buf_let != NULL) {
        par_fill_t f = acomp_par_fill(buf_let->a, buf, buf_len, cnt, cnt_len,
                                      args, arg_lens, nargs, range ? NULL : it,
                                      range ? NULL : &src_ty);
        call = par_fill_call(tc, st, comp, &f, seq);
    }
    velo_ast_node_t *call_st = call != NULL ? derive_expr_stmt(st, call) : NULL;
    velo_ast_node_t *value = derive_ident(st, buf, buf_len);
    if (call_st == NULL || value == NULL) {
        /* The captures were judged shared above, so a NULL call is OOM. */
        velo_ast_free(cnt_let);
        velo_ast_free(count_loop);
        velo_ast_free(buf_let);
        velo_ast_free(call_st);
        velo_ast_free(value);
        if (!tc->failed) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
        }
        return ACOMP_FAILED;
    }
    velo_ast_node_t *stmts[] = {cnt_let, count_loop, buf_let, call_st};
    const size_t n = sizeof stmts / sizeof stmts[0];
    for (size_t k = 0; k < n; k++) {
        if (stmts[k] == NULL) {
            continue;
        }
        if (!acomp_insert(block, at, stmts[k])) {
            for (size_t r = k + 1; r < n; r++) {
                velo_ast_free(stmts[r]);
            }
            velo_ast_free(value);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, comp, "out of memory");
            return ACOMP_FAILED;
        }
        at++;
    }
    if (st->kind == VELO_AST_RETURN) {
        st->a = value;
    } else {
        st->b = value;
    }
    tc_retire_node(tc, comp);
    return ACOMP_SPLICED;
}
