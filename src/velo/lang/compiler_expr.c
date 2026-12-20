/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_expr.c
 * @brief VM compiler: expression lowering helpers and the compile_expr entry.
 *
 * Lambdas, bound arguments, the logical operators, the node-kind predicates,
 * fused tensor chains, typed binary operators, the user-task call, string and
 * dunder chains, and the compile_expr dispatch. The per-kind switch is
 * compile_expr_core (compiler_expr_core.c).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/capture_plan.h" /* every lambda's captures */
#include "velo/lang/chan.h"         /* _type_is_request, _elem_rides_envelope */
#include "velo/lang/closure.h"      /* a capture-less value's static record */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/crossing.h"  /* a spawn argument's copy cell */
#include "velo/lang/dtype.h"     /* VELO_TENSOR_MAX_RANK (the shape bound) */
#include "velo/lang/escape.h"    /* VELO_LANG_LL_SRC_*, _DEST_MAX */
#include "velo/lang/exit_plan.h" /* a long-lived store's placed value */
#include "velo/lang/extern_ffi.h"
#include "velo/lang/fault_plan.h" /* every statement's fault position (S5) */
#include "velo/lang/fuse.h"
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/slot.h" /* velo_lang_slot_kind_of_type (container stamps), _bare_tag */
#include "velo/lang/string.h"
#include "velo/lang/struct.h" /* the layout stamps */
#include "velo/lang/type.h"

/* The STATIC record function-table entry @p fn is read through as a
 * CAPTURE-LESS value (closure.h): allocated at the first
 * MAKE_CLOSURE site that needs it, owned by the program
 * (velo_lang_program_free), read-only at run time. False (co_fail'd, at
 * @p at) on OOM. */
bool
need_value_record(compiler_t *co, int fn, const velo_ast_node_t *at)
{
    if (co->fns[fn].value_record == NULL) {
        co->fns[fn].value_record = velo_lang_closure_static_new(fn);
        if (co->fns[fn].value_record == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, at,
                    "out of memory minting a function value's record");
            return false;
        }
    }
    return true;
}

/* Compile a `lambda` expression: at the creation site emit the captured values
 * + MAKE_CLOSURE, and separately compile the lambda's body into its own chunk
 * (pre-sized slot @c node->aux) whose locals are [captures…, params…]. */
void
compile_lambda(compiler_t *co, const velo_ast_node_t *node)
{
    if (co->fns == NULL) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "lambdas require the whole-program compiler");
        return;
    }
    /* THE CAPTURE SET IS THE PLAN'S (capture_plan.h): the names, in the
     * order the closure stores them. This compiler only maps each name to
     * the enclosing slot it is loaded from. An unknown lambda, or a planned
     * name with no slot here, is an internal disagreement between the plan
     * and this compiler's scoping -- loud, never an empty capture list. */
    const velo_lang_capture_set_t *cs =
        velo_lang_capture_plan_find(co->capplan, node);
    if (cs == NULL) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: the capture plan has no entry for this lambda");
        return;
    }
    int nc = (int)cs->count;
    size_t np = node->items.count;
    for (int i = 0; i < nc; i++) {
        if (local_get_kind(co, cs->caps[i].name, cs->caps[i].name_len,
                           type_slot_kind(cs->caps[i].type)) < 0) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, cs->caps[i].ref,
                    "internal: the capture plan names '%.*s', which is not "
                    "a local of the enclosing body",
                    (int)cs->caps[i].name_len, cs->caps[i].name);
            return;
        }
    }
    int idx = node->aux; /* the pre-assigned function-table slot */

    /* THE CAPTURE BLOCK'S LAYOUT (closure.h): interned once
     * per (lambda, resolved capture types) in the program's table, from the
     * SAME plan types the body's leading locals are typed with below -- so
     * MAKE_CLOSURE stores, and CALL_VALUE loads, each capture by the kind
     * its slot is read as. A lambda capturing nothing is a STATIC record
     * (no layout, no mint). */
    if (nc > 0) {
        const velo_lang_type_t *ctypes[VELO_LANG_MAX_CAPTURES];
        for (int i = 0; i < nc; i++) {
            ctypes[i] = cc_resolve_tvar(cs->caps[i].type);
        }
        if (co->layouts == NULL) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "lambdas capturing locals require the whole-program "
                    "compiler (no layout table)");
            return;
        }
        const velo_lang_struct_layout_t *L = velo_lang_capture_layouts_intern(
            co->layouts, node, ctypes, (size_t)nc);
        if (L == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, node,
                    "out of memory interning a lambda's capture layout");
            return;
        }
        co->fns[idx].capture_layout = L;
    } else if (!need_value_record(co, idx, node)) {
        return;
    }

    /* Creation site: push each capture's current value, then MAKE_CLOSURE. */
    for (int i = 0; i < nc && !co->failed; i++) {
        /* the row the capture's recorded type names (local_get_kind) */
        emit_load(co, local_get_kind(co, cs->caps[i].name, cs->caps[i].name_len,
                                     type_slot_kind(cs->caps[i].type)));
    }
    if (!co->failed) {
        emit(co, VELO_OP_MAKE_CLOSURE, (idx << 8) | nc);
    }
    if (co->fns[idx].decl == node) {
        /* Its body is already compiled: a PARAMETER
         * DEFAULT's lambda is compiled into each CALLER that omits the
         * argument (compile_bound_args), so this node is met once per such
         * call site. The body is the same at every one -- it resolves in
         * the callee's module, which compile_bound_args sets -- so only
         * the creation site above repeats; recompiling it leaked the
         * previous chunk under the memset below. */
        return;
    }

    /* Body: a fresh sub-compilation whose locals are [captures…, params…]. */
    co->fns[idx].name = "<lambda>";
    co->fns[idx].name_len = 8;
    co->fns[idx].decl = node;
    velo_chunk_t *chunk = &co->fns[idx].chunk;
    memset(chunk, 0, sizeof(*chunk));
    /* The lambda's RETURN type is its FUNC type's `elem` (type.h): what a
     * RETURN in its body hands back, and what the kind walk checks that
     * RETURN against. A lambda chunk is only ever a callee
     * frame, never an entry_ret_kind, so ret_kind is otherwise unused --
     * set from the same type anyway (mirrors compile_one). */
    chunk->ret_type =
        node->rtype != NULL ? cc_resolve_tvar(node->rtype->elem) : NULL;
    chunk->ret_kind = velo_lang_slot_kind_of_type(chunk->ret_type);
    /* Mirror compile_one's -1 sentinel too: the memset above left 0, which
     * is a VALID sdecls index — a lambda cannot reach the FILE_EU branch
     * today (it can be neither annotated nor inferred `File ! IoError`),
     * but a zeroed index would silently bake the WRONG decl if that ever
     * changes. */
    chunk->eu_ioerror = -1;
    chunk->eu_tlserror = -1;
    chunk->eu_valueerror = -1;
    chunk->eu_timeouterror = -1;
    compiler_t lco = {.chunk = chunk,
                      .program = co->program,
                      .fns = co->fns,
                      .nfns = co->nfns,
                      /* The @extern binding table: a lambda body may CALL an
                       * @extern task (not name it as a value), and
                       * left unset every such call failed "has no binding in
                       * this build" while native ran it. */
                      .externs = co->externs,
                      .nexterns = co->nexterns,
                      .layouts = co->layouts,
                      /* A lambda body is written where the lambda is, so it
                       * resolves in the SAME module — inherit, do not default.
                       * Left unset this zero-inits to 0 (main), and a lambda in
                       * an imported module would resolve its calls against
                       * MAIN's import list: the checker and the C backend
                       * accept the program, the VM rejects it. */
                      .cur_mod = co->cur_mod,
                      .pos_mod = co->pos_mod,
                      /* Its escapes (a `!`) are planned with its task's. */
                      .xplan = co->xplan,
                      .fplan = co->fplan,
                      .capplan = co->capplan,
                      .rplan = co->rplan,
                      .extplan = co->extplan,
                      .checked = co->checked};
    /* THE LAMBDA'S POSITION is the fault plan's (corollary
     * 2): none of its own — this chunk records no position row, and a
     * fault in it is blamed on the CALLING statement at run time (vm.c's
     * done: caller-frame fallback). A lambda outside any body
     * (a parameter default, compiled into each caller) has no row and no
     * position either. */
    const velo_lang_fault_site_t *lsite =
        velo_lang_fault_plan_find(co->fplan, node);
    assert(lsite == NULL || lsite->blame == NULL);
    lco.cur_line =
        lsite != NULL && lsite->blame != NULL ? lsite->blame->line : 0;
    lco.cur_col = lsite != NULL && lsite->blame != NULL ? lsite->blame->col : 0;
    for (int i = 0; i < nc; i++) {
        /* A capture's type is the plan's: the checker's stamp on the read
         * that captures it -- the one answer both backends size the slot
         * from (native: the env field's ctype). */
        local_append(&lco, cs->caps[i].name, cs->caps[i].name_len,
                     cs->caps[i].type);
    }
    /* The lambda's leading locals -- its captures, then its parameters --
     * are ALSO its chunk's param_types: what the kind walk
     * checks a CALL_VALUE's arguments against and the lane sweeps at pc 0.
     * An unannotated parameter has no rtype of its own; its type is the
     * FUNC signature's (node->rtype->elems[i]). */
    size_t nleading = (size_t)nc + np; /* nc >= 0: a capture count */
    /* One spare entry: never a zero-size calloc, and the bound the static
     * analyser can see holds for every index below. */
    const velo_lang_type_t **ptypes =
        (const velo_lang_type_t **)calloc(nleading + 1, sizeof *ptypes);
    if (ptypes == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return;
    }
    for (int i = 0; i < nc; i++) {
        ptypes[i] = cc_resolve_tvar(cs->caps[i].type);
    }
    const velo_lang_type_t *fsig = cc_resolve_tvar(node->rtype);
    for (size_t i = 0; i < np; i++) {
        const velo_lang_type_t *pt = node->items.items[i]->rtype;
        if (pt == NULL && fsig != NULL && fsig->kind == VELO_LT_FUNC &&
            i < fsig->nelems) {
            pt = fsig->elems[i];
        }
        ptypes[(size_t)nc + i] = cc_resolve_tvar(pt);
        local_append(&lco, node->items.items[i]->text,
                     node->items.items[i]->text_len, pt);
    }
    chunk->param_types = ptypes;
    chunk->nparam_types = nleading;
    chunk->param_slots = chunk->nlocals; /* the leading rows, HI twins in */
    chunk->ret_wide = kind_is_cell(type_slot_kind(chunk->ret_type));
    lco.prologue_done = true;
    compile_expr(&lco, node->a); /* the body expression */
    if (!lco.failed) {
        emit_widen_to(&lco, pushed_value_kind(node->a),
                      type_slot_kind(chunk->ret_type));
        emit_return(&lco);
    }
    co->fns[idx].arity = nc + (int)np; /* leading locals the caller fills */
    local_table_trim(chunk);
    if (lco.failed) {
        co->failed = true;
        co->error = lco.error;
        co->err_line = lco.err_line;
        co->err_col = lco.err_col;
        snprintf(co->err_msg, sizeof(co->err_msg), "%s", lco.err_msg);
    }
}

/* The kind a dict VALUE of static type @p v is stamped with (MAKE_DICT's value
 * kind, dict.h's slot rule): slot.h's
 * velo_lang_slot_kind_of_type -- the type's own kind, except an `@extern`
 * handle (statically a STRUCT, at run time a foreign pointer) and an
 * unrecorded type, both VELO_LT_ANY, a cell. */
velo_lang_type_kind_t
dict_value_kind(const velo_lang_type_t *v)
{
    return velo_lang_slot_kind_of_type(v);
}

/* The VALUE kind of the `**kwargs` dict packed for @p kwargs_param (its
 * annotation `**kwargs: V` is the value type; Dict[str, V]). NOT resolved
 * through the active bindings: those are the CALLER's, and a generic callee's
 * own `V` would match a same-named caller binding by name -- an unresolved
 * var stays VELO_LT_VAR, a cell, which is always correct. */
static velo_lang_type_kind_t
kwargs_value_kind(const velo_ast_node_t *kwargs_param)
{
    return dict_value_kind(kwargs_param != NULL && kwargs_param->a != NULL
                               ? kwargs_param->a->rtype
                               : NULL);
}

/* The element kind a LIST (or a uniform tuple) of static type @p t is stamped
 * with (MAKE_LIST's kind half): the element's
 * slot kind by the dict value column's rule (dict_value_kind -- an `@extern`
 * handle is its bare HANDLE slot, an unrecorded element a cell). A fallible
 * `List[T] ! E` (a  * generator's collected type) reads its ok type. A
 * HETEROGENEOUS tuple has no uniform element (elem NULL) and stamps ANY: its
 * literal compiles to MAKE_TUPLE with a per-position descriptor instead
 * (intern_tuple_kinds, S3b), so this ANY is reached only by MAKE_TUPLE's
 * overflow fallback or an error-recovery TUPLE with no positions; so is the
 * unconstrained empty literal's (`[]`) bottom element (§R9.1). @p t is a
 * recorded list / tuple type (the unrecorded / non-list ANY arm
 * was the checker-less tier's). Every kind is resolved through the active
 * generic bindings; an unresolved var stays VELO_LT_VAR, a cell. */
velo_lang_type_kind_t
list_elem_kind(const velo_lang_type_t *t)
{
    t = cc_resolve_tvar(t);
    if (t != NULL && t->kind == VELO_LT_ERRUNION) {
        t = cc_resolve_tvar(t->elem);
    }
    assert(t != NULL && (t->kind == VELO_LT_LIST || t->kind == VELO_LT_TUPLE) &&
           "a list element kind of an unrecorded or non-list type");
    return dict_value_kind(cc_resolve_tvar(t->elem));
}

/* Intern the per-position kind descriptor of a HETEROGENEOUS tuple literal of
 * static type @p t and arity @p arity into the chunk's tuple_kinds table and
 * return its offset (DEC-412-S3-4 (b)). Position i's kind is
 * its slot kind by the same rule as list_elem_kind's element
 * (dict_value_kind, resolved through the active generic bindings -- an
 * unresolved var stays VELO_LT_VAR, a cell). An identical run already in the
 * table is reused, so a descriptor is stored once per chunk however many
 * literals share it.
 *
 * Returns -1 -- the caller compiles a MAKE_LIST with list_elem_kind's stamp
 * instead -- when @p t is not a heterogeneous tuple (a list, a UNIFORM tuple:
 * its `elem` is set), when its position vector does not match @p arity (an
 * error-recovery TUPLE with no positions), or when the offset or arity would
 * not fit MAKE_TUPLE's packed arg (correct -- ANY is a cell kind -- never a
 * truncation); and -1 with co->failed set on OOM. */
int32_t
intern_tuple_kinds(compiler_t *co, const velo_lang_type_t *t, size_t arity)
{
    t = cc_resolve_tvar(t);
    if (t == NULL || t->kind != VELO_LT_TUPLE || t->elem != NULL ||
        t->elems == NULL || t->nelems != arity || arity == 0 ||
        arity > VELO_TUPLE_MAX_ARITY) {
        return -1;
    }
    velo_chunk_t *ch = co->chunk;
    if (ch->ntuple_kinds > VELO_TUPLE_MAX_OFFSET) {
        return -1;
    }
    /* Write the candidate at the table's tail, then look for an identical
     * run before it: found, the tail is simply not committed. */
    if (ch->ntuple_kinds + arity > ch->tuple_kinds_cap) {
        size_t newcap = ch->tuple_kinds_cap == 0 ? 8 : ch->tuple_kinds_cap;
        while (newcap < ch->ntuple_kinds + arity) {
            newcap *= 2;
        }
        velo_lang_type_kind_t *grown = (velo_lang_type_kind_t *)realloc(
            ch->tuple_kinds, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->tuple_kinds = grown;
        ch->tuple_kinds_cap = newcap;
    }
    velo_lang_type_kind_t *cand = &ch->tuple_kinds[ch->ntuple_kinds];
    for (size_t i = 0; i < arity; i++) {
        cand[i] = dict_value_kind(cc_resolve_tvar(t->elems[i]));
    }
    for (size_t off = 0; off + arity <= ch->ntuple_kinds; off++) {
        if (memcmp(&ch->tuple_kinds[off], cand, arity * sizeof(*cand)) == 0) {
            return (int32_t)off;
        }
    }
    size_t off = ch->ntuple_kinds;
    ch->ntuple_kinds += arity;
    return (int32_t)off;
}

/* The element kind of the `*args` list packed for @p vararg_param (its
 * annotation `*args: T` is the element type; List[T]). NOT resolved through
 * the active bindings, for kwargs_value_kind's reason (they are the
 * CALLER's): an unresolved var stays VELO_LT_VAR, a cell. */
static velo_lang_type_kind_t
vararg_elem_kind(const velo_ast_node_t *vararg_param)
{
    return dict_value_kind(vararg_param != NULL && vararg_param->a != NULL
                               ? vararg_param->a->rtype
                               : NULL);
}

/* The value expression of bound unit @p u (velo_ast_bind_eval_order): a
 * `**kwargs` extra's value, not its KWARG node. */
static const velo_ast_node_t *
bound_unit_value(const velo_bind_result_t *res, int u)
{
    const velo_ast_node_t *e = velo_ast_bind_unit(res, u);
    return u >= res->nfixed + res->nextra_pos ? e->a : e;
}

/* Compile bound unit @p u's value. A bound argument is the CALLER's
 * expression, except where binding supplied the parameter's DEFAULT -- that
 * one is the callee's, and names the callee's types (`p: Priv = Priv(41)`).
 * Compile it in the callee's declaration scope (co_default_scope_enter): its
 * module, so a struct only the callee sees resolves, and none of the caller's
 * locals, so a local named like something the default reads cannot answer
 * for it. */
static void
compile_bound_unit(compiler_t *co, const velo_bind_result_t *res,
                   const velo_ast_node_t *callee_decl, size_t first_param,
                   int u)
{
    const velo_ast_node_t *e = bound_unit_value(res, u);
    uint16_t saved_mod = co->cur_mod;
    size_t saved_floor = co->local_floor;
    if (u < res->nfixed && callee_decl != NULL) {
        size_t pidx = first_param + (size_t)u;
        const velo_ast_node_t *param = pidx < callee_decl->items.count
                                           ? callee_decl->items.items[pidx]
                                           : NULL;
        if (param != NULL && e == param->b) {
            saved_floor = co_default_scope_enter(co, callee_decl->mod_id);
        }
    }
    compile_expr(co, e);
    co_default_scope_leave(co, saved_floor, saved_mod);
}

/* Push bound unit @p u: its temp when it was evaluated ahead (@p tmp[u] >=
 * 0), else its value compiled here. */
static void
push_bound_unit(compiler_t *co, const velo_bind_result_t *res,
                const velo_ast_node_t *callee_decl, size_t first_param, int u,
                const int *tmp)
{
    if (tmp[u] >= 0) {
        emit_load(co, tmp[u]);
    } else {
        compile_bound_unit(co, res, callee_decl, first_param, u);
    }
}

/* Push a bound call's arguments in parameter order: each fixed argument, then
 * (if the callee has `*args`) a MAKE_LIST of the extra positionals, then (if it
 * has `**kwargs`) a MAKE_DICT of the extra keywords (string keys from the
 * argument names). Leaves nfixed + has-vararg + has-kwargs values on the stack
 * — the callee's parameter count.
 *
 * The arguments EVALUATE in source order (velo_ast_bind_eval_order): when
 * keywords are written out of parameter order and two of the arguments could
 * observe each other, every non-inert one is first evaluated, in that order,
 * into a temp, and the layout below loads it. @p order / @p nunits are that
 * order, @p ahead says whether to evaluate ahead at all, and a unit @p snap
 * marks (NULL: none) is evaluated ahead even when inert and deep-copied
 * there, its spawn copy taken at that point.
 *
 * @p first_param is the offset velo_ast_bind_call was given (1 for the lazy
 * METHOD for-in, whose self is pushed by the caller; 0 everywhere else) —
 * `res->fixed` is indexed from THERE, so the parameter belonging to fixed[i]
 * is items[first_param + i]. Threaded rather than assumed: the lazy set
 * admits omitted DEFAULTS now, and reading items[i] for a method would test
 * the wrong parameter's default and compile it in the wrong module. */
static void
compile_bound_args_snap(compiler_t *co, const velo_bind_result_t *res,
                        const velo_ast_node_t *callee_decl, size_t first_param,
                        const velo_lang_type_kind_t *kinds, int nunits,
                        const int *order, bool ahead, const bool *snap)
{
    int tmp[VELO_AST_BIND_UNITS];
    for (int u = 0; u < VELO_AST_BIND_UNITS; u++) {
        tmp[u] = -1;
    }
    for (int i = 0; ahead && i < nunits && !co->failed; i++) {
        const velo_ast_node_t *e = bound_unit_value(res, order[i]);
        bool copy_here = snap != NULL && snap[order[i]];
        if (velo_ast_arg_is_inert(e) && !copy_here) {
            continue; /* no effect to order: evaluated in its place */
        }
        compile_bound_unit(co, res, callee_decl, first_param, order[i]);
        if (copy_here && !co->failed) {
            /* the spawn's copy of this argument, taken where it is
             * evaluated (velo_ast_bind_copy_shows) */
            int off = store_print_type(co, cc_resolve_tvar(e->rtype), false);
            if (off < 0) {
                return;
            }
            emit(co, VELO_OP_DEEPCOPY, VELO_DEEPCOPY_ARG(off, true));
        }
        int t = local_temp_kind(co, (velo_vm_kind_t)pushed_value_kind(e));
        if (t < 0) {
            return; /* out of memory: co->failed is set */
        }
        emit_store(co, t);
        tmp[order[i]] = t;
    }
    size_t pushed = 0; /* the cursor over @p kinds: one per argument pushed */
    for (int i = 0; i < res->nfixed && !co->failed; i++) {
        size_t pidx = first_param + (size_t)i;
        const velo_ast_node_t *param =
            callee_decl != NULL && pidx < callee_decl->items.count
                ? callee_decl->items.items[pidx]
                : NULL;
        if (res->fixed[i] == NULL) {
            /* An `@extern` OUT parameter: the binder writes no argument into
             * its slot because the call site writes none, and the C callee
             * writes THROUGH it. Push NOTHING — the descriptor records the
             * position and the marshaller passes the address of a scratch
             * slot there. This is the ONE walker every bind path funnels
             * through, which is why the rule lives here and not at each
             * caller. */
            continue;
        }
        push_bound_unit(co, res, callee_decl, first_param, i, tmp);
        /* Into the PARAMETER's slot kind: a bare variant
         * into a sum-typed parameter gains its tag here. The kind is the
         * caller's explicit column (an `@extern`'s descriptor kinds) or the
         * declaration's recorded parameter type; an `@extern` declaration
         * records none (NULL; its caller passes @p kinds), and an unrecorded
         * type widens nothing. */
        if (!co->failed) {
            if (kinds != NULL) {
                emit_widen_to(co, pushed_value_kind(res->fixed[i]),
                              (velo_vm_kind_t)kinds[pushed]);
            } else if (param != NULL && param->rtype != NULL) {
                emit_widen_to(co, pushed_value_kind(res->fixed[i]),
                              type_slot_kind(param->rtype));
            }
        }
        pushed++;
    }
    if (res->vararg_param != NULL) {
        velo_vm_kind_t vk = (velo_vm_kind_t)vararg_elem_kind(res->vararg_param);
        for (int e = 0; e < res->nextra_pos && !co->failed; e++) {
            push_bound_unit(co, res, callee_decl, first_param, res->nfixed + e,
                            tmp);
            emit_widen_to(co, pushed_value_kind(res->extra_pos[e]), vk);
        }
        emit(co, VELO_OP_MAKE_LIST,
             VELO_CONTAINER_ARG(res->nextra_pos,
                                vararg_elem_kind(res->vararg_param)));
    }
    if (res->kwargs_param != NULL) {
        for (int e = 0; e < res->nextra_kw && !co->failed; e++) {
            const velo_ast_node_t *kw = res->extra_kw[e];
            int si = add_raw_str_lit(co, kw->text, kw->text_len);
            if (co->failed) {
                return;
            }
            emit(co, VELO_OP_MAKE_STRING, si); /* the key */
            push_bound_unit(co, res, callee_decl, first_param,
                            res->nfixed + res->nextra_pos + e,
                            tmp); /* the value */
            emit_widen_to(co, pushed_value_kind(kw->a),
                          (velo_vm_kind_t)kwargs_value_kind(res->kwargs_param));
        }
        /* **kwargs keys are keyword names (always str); a value is the
         * annotated element type (`**kwargs: V` is Dict[str, V]). */
        emit(co, VELO_OP_MAKE_DICT,
             VELO_DICT_ARG(res->nextra_kw, VELO_LT_STRING,
                           kwargs_value_kind(res->kwargs_param)));
    }
}

/* compile_bound_args_snap in evaluation order, copying nothing early. */
void
compile_bound_args(compiler_t *co, const velo_bind_result_t *res,
                   const velo_ast_node_t *callee_decl, size_t first_param,
                   const velo_lang_type_kind_t *kinds)
{
    int order[VELO_AST_BIND_UNITS];
    bool reorder = false;
    int nunits = velo_ast_bind_eval_order(res, order, &reorder);
    compile_bound_args_snap(co, res, callee_decl, first_param, kinds, nunits,
                            order, reorder, NULL);
}

/* Whether a spawn argument of static type @p t crosses by COPY (the E1 cell
 * VELO_OP_SPAWN reads; a parallel-for child's Array buffer is shared). */
static bool
spawn_arg_copies(const velo_lang_type_t *t, bool pfor)
{
    t = cc_resolve_tvar(t);
    if (t == NULL) {
        return false;
    }
    velo_lang_cross_edge_t edge = pfor && velo_lang_cross_pfor_shares(t)
                                      ? VELO_LANG_CROSS_PFOR_BUFFER
                                      : VELO_LANG_CROSS_SPAWN_ARG;
    return velo_lang_crossing(edge, velo_lang_cross_row_of(t->kind)).mode ==
           VELO_LANG_CROSS_MODE_COPY;
}

void
compile_spawn_bound_args(compiler_t *co, const velo_bind_result_t *res,
                         const velo_ast_node_t *callee_decl, bool pfor)
{
    int order[VELO_AST_BIND_UNITS];
    bool reorder = false;
    int nunits = velo_ast_bind_eval_order(res, order, &reorder);
    bool copied[VELO_AST_BIND_UNITS] = {false};
    for (int u = 0; u < res->nfixed; u++) {
        const velo_ast_node_t *param = (size_t)u < callee_decl->items.count
                                           ? callee_decl->items.items[u]
                                           : NULL;
        copied[u] = res->fixed[u] != NULL && param != NULL &&
                    spawn_arg_copies(param->rtype, pfor);
    }
    /* An extra lands in the `*args` list / `**kwargs` dict, whose copy
     * copies each element by the element type: the annotation's (`a`),
     * where a fixed parameter's rtype is the parameter's own type. */
    for (int e = 0; e < res->nextra_pos; e++) {
        copied[res->nfixed + e] =
            res->vararg_param->a != NULL &&
            spawn_arg_copies(res->vararg_param->a->rtype, pfor);
    }
    for (int e = 0; e < res->nextra_kw; e++) {
        copied[res->nfixed + res->nextra_pos + e] =
            res->kwargs_param->a != NULL &&
            spawn_arg_copies(res->kwargs_param->a->rtype, pfor);
    }
    bool snap[VELO_AST_BIND_UNITS];
    bool shows = velo_ast_bind_copy_shows(res, order, nunits, copied, snap);
    compile_bound_args_snap(co, res, callee_decl, 0, NULL, nunits, order,
                            reorder || shows, snap);
}

/* Lower a short-circuit `and`/`or` over BOOLS (bool-only since the
 * truthiness removal; the result is one of the operands, which is always a
 * bool). The deciding operand is kept with DUP so it survives the branch
 * (JUMP_IF_FALSE_BOOL pops the duplicated copy); the RHS is skipped when
 * the LHS already decides. */
void
compile_logical(compiler_t *co, const velo_ast_node_t *node)
{
    compile_expr(co, node->a);
    if (node->op == VELO_TOK_KW_OR) {
        /* a; DUP; JIF Lrhs (a falsy); JUMP end (keep a); Lrhs: POP; b; end: */
        emit(co, VELO_OP_DUP, 0);
        int to_rhs = emit_jump_if_false(co, 0);
        int to_end = emit(co, VELO_OP_JUMP, 0);
        patch_jump(co, to_rhs);
        emit(co, VELO_OP_POP, 0);
        compile_expr(co, node->b);
        patch_jump(co, to_end);
        return;
    }
    /* a and b: a; DUP; JIF end (keep a, a falsy); POP; b; end: */
    emit(co, VELO_OP_DUP, 0);
    int to_end = emit_jump_if_false(co, 0);
    emit(co, VELO_OP_POP, 0);
    compile_expr(co, node->b);
    patch_jump(co, to_end);
}

/* True if @p n has a recorded static type of exactly `int`. Drives de-boxed
 * typed-opcode selection: an int-typed operand is guaranteed to be an int at
 * runtime, so the typed handler can read its raw slot without a tag check. A
 * missing rtype (checker gave up / recording off) or any non-int type answers
 * false, so the operand gets no typed-int op — and, absent any typed op, the
 * operator is a compile error (there is no generic tag-dispatched fallback). */

bool
node_is_int(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL && t->kind == VELO_LT_INT;
}

/* A statically char-valued operand. A char is a code point, int-represented at
 * runtime, so it is int-like for the ONLY operators the checker admits on it —
 * `==`/`!=` and ordering (both lower to the typed int ops). The checker rejects
 * char arithmetic, so a char never reaches an add/mul path. */
bool
node_is_char(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL && t->kind == VELO_LT_CHAR;
}

/* A statically float-valued operand. Always FLOAT-tagged at runtime (scalar +
 * container-element int->float widening), so a typed float op reads raw .as.f
 * without the tag. A both-float pair uses the typed float op directly; a mixed
 * int/float pair widens its int side (a trailing I2F) and then uses it too, so
 * neither needs a runtime tag dispatch. */
bool
node_is_float(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL && t->kind == VELO_LT_FLOAT;
}

/* A statically string-valued operand (str is never None), so `==`/`!=` can
 * compare bytes directly without reading the runtime tag. A `bytes` value
 * counts too: it IS a velo_lang_string at run time, and
 * every typed op this predicate selects (EQ/NE/ordering/CONCAT_STR, the str
 * literal-pattern class) is a byte-wise op the checker admits for bytes on
 * exactly the terms it admits for str — a str/bytes MIX never reaches here
 * (the checker rejects it), so the two kinds meet only with themselves. */
bool
node_is_string(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL && (t->kind == VELO_LT_STRING || t->kind == VELO_LT_BYTES);
}

/* Whether @p n is statically a REFERENCE type — a struct, a protocol or sum
 * (a struct under another name at runtime), or None (the NULL object pointer).
 * Two such operands to ==/!= compare by object pointer, so the typed EQ_REF/
 * NE_REF ops read them tag-free (`node == None`, struct identity). */
bool
node_is_ref(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL &&
           (t->kind == VELO_LT_STRUCT || t->kind == VELO_LT_PROTOCOL ||
            t->kind == VELO_LT_SUM || t->kind == VELO_LT_NONE);
}

/* Whether @p n is statically an enum. An enum value is int-represented at
 * runtime (its ordinal in .as.i), so treating it as int-like lets ==/!= against
 * another int-like operand run EQ_INT (or, paired with a float, widen to
 * EQ_FLOAT) tag-free — and lets `|`/`&`/`^` on a `@flags` enum pair run the
 * typed int bit ops the same way. Enum arithmetic (and bitwise outside a
 * `@flags` pair) is a checker error, and == against a non-numeric
 * (cross-class) operand is also a checker error, so the typed op always sees
 * int-like or float operands. */
bool
node_is_enum(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL && t->kind == VELO_LT_ENUM;
}

/* The comparability class of a literal-pattern operand: a value is only ever
 * equal to one in its OWN class — numbers (int/float/bool/enum) to numbers,
 * strings to strings, references (struct/protocol/sum/None) to references. The
 * checker records the subject's type on @p n (a pattern) or the literal keeps
 * its own; either projects to one class. */
typedef enum {
    PC_UNKNOWN,
    PC_NUMBER,
    PC_STRING,
    PC_REF,
    PC_UNCOMPARABLE /**< a container / handle / function SUBJECT */
} pat_class_t;
static pat_class_t
pattern_class(const velo_ast_node_t *n)
{
    if (node_is_string(n)) {
        return PC_STRING;
    }
    if (node_is_int(n) || node_is_float(n) || node_is_bool(n) ||
        node_is_enum(n) || node_is_char(n)) {
        /* A char is int-represented and compares by code point; the checker
         * already keeps char patterns char-vs-char, so the number class's
         * folding is exact for it. */
        return PC_NUMBER;
    }
    if (node_is_ref(n)) {
        return PC_REF;
    }
    {
        /* only a monomorphized clone reaches here with such a
         * subject (the checker refuses it elsewhere): the arm is dead
         * for this instantiation. No literal is ever in this class, so a
         * pair containing it always differs and folds. */
        const velo_lang_type_t *t =
            cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
        if (t != NULL) {
            switch (t->kind) {
            case VELO_LT_LIST:
            case VELO_LT_DICT:
            case VELO_LT_SET:
            case VELO_LT_TUPLE:
            case VELO_LT_ARRAY:
            case VELO_LT_CHAN:
            case VELO_LT_SHARED_DICT:
            case VELO_LT_SHARED_SET:
            case VELO_LT_SHARED_LIST:
            case VELO_LT_SERVED_DICT:
            case VELO_LT_RANGE:
            case VELO_LT_FILE:
            case VELO_LT_SOCKET:
            case VELO_LT_FUNC:
            case VELO_LT_FUTURE:
                return PC_UNCOMPARABLE;
            default:
                break;
            }
        }
    }
    return PC_UNKNOWN; /* unrecorded — a well-typed pattern never lands here */
}

/* The enum DECL a pattern operand's type names, or NULL if its type is not
 * (statically) an enum. Backlog PC_NUMBER lumps int/float/bool/enum/char
 * together because they interconvert (float/int CAN be equal), but two
 * DIFFERENT enums never can — `Color.RED` and `Size.SMALL` are both
 * PC_NUMBER yet share no representation the language considers equal (see
 * typecheck_expr.c's eq_comparable: "an enum compares ONLY to the SAME enum —
 * never to a different enum, and never to a plain number"). Without this, a
 * cross-enum (or enum-vs-plain-number) literal pattern was NOT folded by
 * pattern_never_matches and instead compiled to a bare EQ_INT — silently
 * matching whenever the two ordinals happened to coincide (measured:
 * `case Size.SMALL:` against `Color.RED`, both ordinal 0, matched). Applies
 * identically whether @p n is a bare/or-pattern literal or a SEQUENCE
 * element/tuple-position sub-pattern — compile_pattern_test's PAT_SEQUENCE
 * arm recurses into compile_pattern_test per element, reaching the same
 * PAT_LITERAL arm there (compiler_stmt.c). */
const velo_ast_node_t *
pattern_enum_decl(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return (t != NULL && t->kind == VELO_LT_ENUM) ? t->sdecl : NULL;
}

/* Whether a literal pattern is PROVABLY type-mismatched, so it can never match
 * (velo permits it Python-style — `case "x":` on an int subject, or `case 5:`
 * on a str field). A value only equals one in its own comparability class, so a
 * cross-class subject/literal pair never matches; the compiler folds it to an
 * unconditional skip (see compile_pattern_test), avoiding a runtime comparison.
 * Same-class pairs (incl. numeric-cross like float/int, which CAN be equal) are
 * NOT folded — compile_pattern_eq lowers them to a typed op — EXCEPT within
 * PC_NUMBER an enum operand narrows the rule further: it must name the SAME
 * enum decl as the other side (which must itself be that enum), or the pair
 * folds too (pattern_enum_decl). */
bool
pattern_never_matches(const velo_ast_node_t *pat)
{
    pat_class_t s = pattern_class(pat);
    pat_class_t l = pattern_class(pat->a);
    if (s == PC_UNKNOWN || l == PC_UNKNOWN) {
        return false;
    }
    if (s != l) {
        return true;
    }
    if (s == PC_NUMBER) {
        const velo_ast_node_t *sd = pattern_enum_decl(pat);
        const velo_ast_node_t *ld = pattern_enum_decl(pat->a);
        if (sd != NULL || ld != NULL) {
            return sd != ld;
        }
    }
    return false;
}

/* The static key kind of a dict-typed node (Dict[K,V] -> K) / element kind of a
 * set-typed node (Set[E] -> E), packed into MAKE_DICT/MAKE_SET so the VM stamps
 * the container's key_kind/elem_kind (de-box C). The container's type is
 * recorded (compile_one requires it); a NULL key is the
 * unconstrained empty literal's (`{}`) bottom element, stamped ANY: the dict
 * holds nothing (docs/vm-debox-design.md §R9.1, §R12). */
velo_lang_type_kind_t
node_dict_key_kind(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    assert(t != NULL && "an unrecorded dict / set type");
    const velo_lang_type_t *k = cc_resolve_tvar(t->key);
    return k != NULL ? k->kind : VELO_LT_ANY;
}

/* @ref compile_key_operand (compiler_internal.h). */
bool
compile_key_operand(compiler_t *co, const velo_ast_node_t *key,
                    const velo_ast_node_t *c)
{
    compile_expr(co, key);
    const velo_lang_type_t *t = cc_resolve_tvar(c != NULL ? c->rtype : NULL);
    const velo_lang_type_t *k =
        t == NULL ? NULL
                  : cc_resolve_tvar(t->kind == VELO_LT_SET ? t->elem : t->key);
    if (k == NULL || k->kind != VELO_LT_OPTIONAL) {
        return false;
    }
    emit_widen_to(co, pushed_value_kind(key), VELO_LT_OPTIONAL);
    return true;
}

/* The static VALUE kind of a dict-typed node (Dict[K,V] -> V), for MAKE_DICT.
 */
velo_lang_type_kind_t
node_dict_value_kind(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return dict_value_kind(t != NULL ? cc_resolve_tvar(t->elem) : NULL);
}

/* The static element kind of a Set[E] node -> E, baked into MAKE_SET /
 * SET_FROM_LIST so the VM stamps the set by its static element type, never
 * the runtime tag (de-box C/D). The set's type is recorded; a
 * NULL element is the unconstrained empty literal's (`set()`) bottom
 * element, stamped ANY (§R9.1). A channel's element kind is NOT this raw
 * type kind but its slot kind (chan_elem_slot_kind). */
velo_lang_type_kind_t
node_elem_kind(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    assert(t != NULL && "an unrecorded set type");
    const velo_lang_type_t *e = cc_resolve_tvar(t->elem);
    return e != NULL ? e->kind : VELO_LT_ANY;
}

/* The FULL static element type of an elem-bearing container node (the kind
 * alone cannot describe a List[Point] or a Dict[str, List[int]]). NULL if
 * unrecorded. Used by CHAN_SEND / CHAN_RECV to drive a by-reference element's
 * type-directed deep copy. */
static const velo_lang_type_t *
node_elem_type(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return (t != NULL) ? cc_resolve_tvar(t->elem) : NULL;
}

/* THE channel element kind: the SLOT kind a value of the
 * channel element / reply type @p t rides on the operand stack
 * (velo_lang_slot_kind_of_type, the dict value / list element column's
 * rule: an `@extern` handle -- statically a STRUCT -- is HANDLE, its bare
 * foreign pointer (it was the two-slot ANY cell until then), an
 * unrecorded type ANY). Baked into every channel mover's arg (CHAN_SEND,
 * CHAN_RECV, CHAN_RECV_CALL, CHAN_FOR_NEXT, CHAN_ASK's request, CHAN_REPLY),
 * which the VM reads as the operand's WIDTH and the walker as the popped /
 * pushed kind; the arm picks its transport from the same kind
 * (velo_lang_chan_elem_rides_envelope). The raw type kind (STRUCT for a
 * handle) is the wrong test: the arm would move one slot of a two-slot
 * value (and read a foreign pointer as a velo struct). */
velo_lang_type_kind_t
chan_slot_kind(const velo_lang_type_t *t)
{
    return velo_lang_slot_kind_of_type(cc_resolve_tvar(t));
}

/* chan_slot_kind of channel operand @p chan_node's ELEMENT type. */
velo_lang_type_kind_t
chan_elem_slot_kind(const velo_ast_node_t *chan_node)
{
    return chan_slot_kind(node_elem_type(chan_node));
}

/* The slot kind FOR_ITER pushes for one element of @p iterable:
 * the kind of what the loop variable is bound to, by the iterable's
 * recorded type -- a list's / uniform tuple's / set's element, a dict's KEY
 * (`for k in d`), an int for a range or a bytes, a str for a str or a File,
 * an Array's widened compute scalar. A comprehension's binder gets this
 * kind too (the checker records its element type on no node; a `for`
 * statement's is the FOR node's rtype). The iterable's type is recorded.
 * The VM-side twin of codegen's binding_ctype: a kind, not a
 * type. */
velo_vm_kind_t
iter_elem_kind(const velo_ast_node_t *iterable)
{
    const velo_lang_type_t *t =
        cc_resolve_tvar(iterable != NULL ? iterable->rtype : NULL);
    assert(t != NULL && "an unrecorded iterable type");
    switch (t->kind) {
    case VELO_LT_LIST:
        /* An unconstrained empty literal has no element (NULL); iterating one
         * is refused by the checker, so a loop / comprehension
         * binder always has a typed element here. */
        assert(t->elem != NULL && "iterating an element-less list");
        return (velo_vm_kind_t)list_elem_kind(t);
    case VELO_LT_TUPLE:
        return (velo_vm_kind_t)list_elem_kind(t);
    case VELO_LT_SET:
        assert(t->elem != NULL && "iterating an element-less set");
        return (velo_vm_kind_t)dict_value_kind(cc_resolve_tvar(t->elem));
    case VELO_LT_DICT:
        assert(t->key != NULL && "iterating a key-less dict");
        return (velo_vm_kind_t)dict_value_kind(cc_resolve_tvar(t->key));
    case VELO_LT_RANGE:
    case VELO_LT_BYTES:
        return VELO_LT_INT;
    case VELO_LT_STRING:
    case VELO_LT_FILE:
        return VELO_LT_STRING;
    case VELO_LT_ARRAY:
        return velo_dtype_class(t->dtype) == VELO_DTYPE_CLASS_FLOAT
                   ? VELO_LT_FLOAT
                   : VELO_LT_INT;
    default:
        return VELO_LT_ANY;
    }
}

/* The low-24-bit half of a CHAN_SEND / CHAN_RECV arg, given the channel operand
 * @p chan_node and its slot kind @p ek. For an element that rides the
 * envelope (a by-reference COPY element or a two-slot cell,
 * velo_lang_chan_elem_rides_envelope) that is the offset into the chunk's
 * print_types table of the channel's FULL element type — the 8-bit kind cannot
 * describe a List[Point], and the copy at both ends of the channel is
 * type-directed. A scalar element needs no type (the kind says how to pack the
 * bits), so the field stays 0. Also 0 on OOM, with co->failed set, so the
 * half-built chunk is discarded. */
int32_t
chan_type_arg(compiler_t *co, const velo_ast_node_t *chan_node,
              const velo_lang_type_t *type, velo_lang_type_kind_t ek)
{
    if (!velo_lang_chan_elem_rides_envelope(ek)) {
        return 0;
    }
    int off = store_print_type(co, type, false);
    if (off < 0) {
        return 0; /* OOM (co->failed set) */
    }
    if (off > 0x00FFFFFF) {
        /* Fail LOUDLY rather than truncate: a silently wrapped offset would
         * hand the VM some other type to copy the element by. Mirrors
         * emit_cow_local's guard on the same table. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, chan_node,
                "too many types to encode a channel element");
        return 0;
    }
    return (int32_t)off;
}

/* chan_type_arg for the channel's own ELEMENT type — every send/recv site,
 * and ask's request (a REPLY passes the channel type's key instead). */
int32_t
chan_elem_type_arg(compiler_t *co, const velo_ast_node_t *chan_node,
                   velo_lang_type_kind_t ek)
{
    return chan_type_arg(co, chan_node, node_elem_type(chan_node), ek);
}

/* The static type kind of a node, baked into INDEX so the VM dispatches on
 * the container's static type, not the runtime tag (de-box D). The type is
 * recorded (compile_one requires it). */
velo_lang_type_kind_t
node_type_kind(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    assert(t != NULL && "an unrecorded node type");
    return t->kind;
}

/* Pack @p iterable's static kind into FOR_ITER @p at's arg, which already holds
 * the patched exit-jump target in the low 24 bits (de-box D). The target is a
 * chunk instruction index; guard the (absurd) case where it overflows 24 bits,
 * since every other jump uses the full int32 arg. */
void
pack_for_iter_kind(compiler_t *co, int at, const velo_ast_node_t *iterable,
                   velo_vm_kind_t elem)
{
    if ((uint32_t)co->chunk->code[at].arg > 0x00FFFFFFu) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, iterable, "loop body too large");
        return;
    }
    /* ... and the ELEMENT's width (VELO_FOR_ITER_ARG): the
     * loop variable's static kind, also the site's result row. */
    co->chunk->code[at].arg = VELO_FOR_ITER_ARG(
        co->chunk->code[at].arg, node_type_kind(iterable), kind_is_cell(elem));
}

/* A statically bool-valued operand (a comparison result, `and`/`or`, or a bool
 * var) — always BOOL-tagged at runtime, so a conditional jump can read .as.b
 * directly (conditions are bool since the truthiness removal). */
bool
node_is_bool(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = cc_resolve_tvar((n != NULL) ? n->rtype : NULL);
    return t != NULL && t->kind == VELO_LT_BOOL;
}

/* Compile a tensor op's INT operand (a shape extent, an index, a slice bound
 * or step, an axis) so the stack holds an INT, whatever the checker admitted:
 * a bool operand (bool-is-int) is converted by B2I here. The tensor arms read
 * every such operand as `.as.i` with no tag read, and a bool's
 * payload is `.as.b` -- reading it as `.as.i` would depend on the union's
 * unspecified other bytes, and before this an INT-else-0 tag test silently
 * read `True` as 0 (a VM/native divergence the C backend never had). */
void
compile_tensor_int(compiler_t *co, const velo_ast_node_t *n)
{
    compile_expr(co, n);
    if (!co->failed && node_is_bool(n)) {
        emit(co, VELO_OP_B2I, 0);
    }
}

/* Emit a conditional jump on the top-of-stack condition. Every condition is
 * a BOOL (the checker's require_bool_cond — the truthiness removal), so
 * this is always the direct .as.b branch; the old VELO_OP_TRUTHY reduction
 * is gone with the feature. Returns the branch instruction index (for
 * patch_jump), like emit(). */
int
emit_jump_if_false(compiler_t *co, int target)
{
    return emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, target);
}

/* ======================================================================== */
/* THE FUSED-CHAIN COMPILE — the VM's twin of the                            */
/* C backend's automatic elementwise fusion (codegen_stmt_fuse.c's
 * lower_fused_bind). */
/* See fuse.h for why this exists: without it, the VM's                   */
/* ordinary compile of `d = a * b + c` materialises `a * b` as its own      */
/* array (narrowed to the storage format) before computing `+ c`, which is  */
/* a SECOND rounding native's single-loop fused emission never pays — a     */
/* silent divergence for the identical program.                            */
/* ======================================================================== */

/* Register a fused-chain recipe (fuse.h; @p steps is TAKEN, not copied — the
 * pool owns it from here) in the chunk; returns its index (-1 on OOM, in
 * which case @p steps is freed here since the caller does not own it).
 * VELO_OP_TENSOR_FUSED_BINOP references it. */
static int
add_fuse_recipe(compiler_t *co, velo_fuse_step_t *steps, uint32_t nsteps,
                uint32_t nleaves, uint32_t nscalars, uint32_t max_depth,
                int32_t dtype, bool is_float)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->nfuse_recipes == ch->fuse_recipes_cap) {
        size_t newcap =
            ch->fuse_recipes_cap == 0 ? 4 : ch->fuse_recipes_cap * 2;
        velo_fuse_recipe_t *grown = (velo_fuse_recipe_t *)realloc(
            ch->fuse_recipes, newcap * sizeof(*ch->fuse_recipes));
        if (grown == NULL) {
            free(steps);
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->fuse_recipes = grown;
        ch->fuse_recipes_cap = newcap;
    }
    ch->fuse_recipes[ch->nfuse_recipes] =
        (velo_fuse_recipe_t){.steps = steps,
                             .nsteps = nsteps,
                             .nleaves = nleaves,
                             .nscalars = nscalars,
                             .max_depth = max_depth,
                             .dtype = dtype,
                             .is_float = is_float ? 1 : 0};
    return (int)ch->nfuse_recipes++;
}

/* Appends one RPN step to the growable buffer (*steps, *nsteps, *cap).
 * Returns false on OOM (the caller's *steps is left valid — either the old
 * buffer or NULL — so its own cleanup can still free() it). */
static bool
fuse_step_push(velo_fuse_step_t **steps, uint32_t *nsteps, uint32_t *cap,
               velo_fuse_step_kind_t kind, int32_t a)
{
    if (*nsteps == *cap) {
        uint32_t newcap = *cap == 0 ? 8 : *cap * 2;
        velo_fuse_step_t *grown = (velo_fuse_step_t *)realloc(
            *steps, (size_t)newcap * sizeof(**steps));
        if (grown == NULL) {
            return false;
        }
        *steps = grown;
        *cap = newcap;
    }
    (*steps)[*nsteps].kind = (uint8_t)kind;
    (*steps)[*nsteps].a = a;
    (*nsteps)++;
    return true;
}

/* @p n's index within the already-collected @p leaves — matches
 * velo_ast_fuse_collect_leaves's own dedup-by-lexeme rule. @p n is always a
 * member: the caller only ever calls this on a leaf a prior
 * velo_ast_fuse_collect_leaves pass over the SAME tree already admitted. */
static int32_t
fuse_leaf_index(const velo_ast_node_t *n, const velo_ast_node_t *const *leaves,
                size_t nleaves)
{
    for (size_t i = 0; i < nleaves; i++) {
        if (leaves[i]->text_len == n->text_len &&
            memcmp(leaves[i]->text, n->text, n->text_len) == 0) {
            return (int32_t)i;
        }
    }
    /* ASSERT FIRST ON A SAVED PREDICATE (the park-count guard's own shape,
     * CLAUDE.md): unreachable per the doc above, but a `0` fallback here
     * would be a SILENTLY WRONG leaf reference rather than a loud compiler
     * bug — velo_ast_fuse_collect_leaves (ast.c) refuses this same way for
     * the identical reason. */
    assert(false && "internal: a fused-chain leaf is not in its own set");
    return 0; /* Release degrades to a safe in-range index. */
}

/* @p n's index within the already-collected @p scalars — by NODE IDENTITY,
 * which is exactly the rule velo_ast_fuse_collect_scalars collected them
 * under (no dedup), so the lookup is exact rather than lexeme-approximate.
 * @p n is always a member, for the same reason fuse_leaf_index's is. */
static int32_t
fuse_scalar_index(const velo_ast_node_t *n,
                  const velo_ast_node_t *const *scalars, size_t nscalars)
{
    for (size_t i = 0; i < nscalars; i++) {
        if (scalars[i] == n) {
            return (int32_t)i;
        }
    }
    assert(false && "internal: a fused-chain scalar is not in its own set");
    return 0; /* Release degrades to a safe in-range index. */
}

/* Walks @p n post-order, appending its RPN steps. Mirrors codegen_stmt_fuse.c's
 * fuse_scalar_expr's own recursion EXACTLY (tensor leaf -> load; scalar leaf
 * -> push the broadcast operand; CALL -> recurse into the receiver then relu;
 * BINARY -> recurse into `a`, then `b`, then the operator) so the two backends
 * compute the identical formula in the identical order — never spelling
 * `+`/`-`/`*`/`/`/`relu` a second way, the same discipline fuse_scalar_expr's
 * own doc names. */
static bool
build_fuse_steps(const velo_ast_node_t *n, const velo_ast_node_t *const *leaves,
                 size_t nleaves, const velo_ast_node_t *const *scalars,
                 size_t nscalars, velo_fuse_step_t **steps, uint32_t *nsteps,
                 uint32_t *cap)
{
    if (velo_ast_fuse_scalar_leaf_ok(n)) {
        /* BEFORE the IDENT arm: a scalar leaf may be an IDENT too, and it is
         * a different operand vector. The SHARED predicate decides, so the
         * walk cannot classify a node differently from the collector that
         * sized the vector. */
        return fuse_step_push(steps, nsteps, cap, VELO_FUSE_STEP_SCALAR,
                              fuse_scalar_index(n, scalars, nscalars));
    }
    if (n->kind == VELO_AST_IDENT) {
        return fuse_step_push(steps, nsteps, cap, VELO_FUSE_STEP_LEAF,
                              fuse_leaf_index(n, leaves, nleaves));
    }
    if (n->kind == VELO_AST_CALL) {
        /* RELU keeps its own zero-argument step; the transcendentals
         * (classifier C4) share ONE step kind selected by
         * `velo_ast_tensor_unary_op` — see VELO_FUSE_STEP_UNARYFN's own doc
         * (fuse.h) for why the two are not unified into one step too. */
        bool unaryfn = velo_ast_call_is_tensor_unaryfn(n->aux);
        return build_fuse_steps(velo_ast_view_recv(n), leaves, nleaves, scalars,
                                nscalars, steps, nsteps, cap) &&
               fuse_step_push(steps, nsteps, cap,
                              unaryfn ? VELO_FUSE_STEP_UNARYFN
                              : n->aux ==
                                      (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ABS
                                  ? VELO_FUSE_STEP_ABS
                                  : VELO_FUSE_STEP_RELU,
                              unaryfn ? velo_ast_tensor_unary_op(n->aux) : 0);
    }
    return build_fuse_steps(n->a, leaves, nleaves, scalars, nscalars, steps,
                            nsteps, cap) &&
           build_fuse_steps(n->b, leaves, nleaves, scalars, nscalars, steps,
                            nsteps, cap) &&
           fuse_step_push(steps, nsteps, cap, VELO_FUSE_STEP_BINOP,
                          velo_ast_tensor_binop(n->op));
}

/* The widest the evaluator's per-element stack ever gets for @p n's chain,
 * which is NOT `nsteps` (a reused leaf, `a + a + a + ...`, has many LEAF
 * steps but never needs more than 2 live slots at once: each is consumed by
 * the very next BINOP). Walks the SAME tree `build_fuse_steps` does, one
 * more time, purely to size the evaluator's scratch buffer (array.c's
 * `velo_lang_array_fused_eval`) so a realistic chain needs no allocation at
 * all — see fuse.h's own doc on `max_depth`.
 *
 * THIS IS NOT THE TEXTBOOK SETHI-ULLMAN COUNT, and an earlier version of
 * this function that used it (`da == db ? da + 1 : max(da, db)`) was a REAL
 * bug clang-tidy's ArrayBound analyzer caught before it shipped: that
 * formula is only a valid bound under OPTIMAL evaluation order (visit the
 * heavier subtree FIRST), which `build_fuse_steps` does not do and must
 * not — it always visits `n->a` then `n->b`, in the ONE order
 * codegen_stmt_fuse.c's `fuse_scalar_expr` also uses, because reordering
 * operand evaluation is exactly the kind of divergence this whole fix exists to
 * close. Under a FIXED left-then-right order, the left's one result sits on the
 * stack for the ENTIRE time the right subtree is evaluated, so a heavier right
 * subtree costs one MORE register than the optimal-order formula would
 * charge: `max(da, db + 1)`, not `max(da, db)`/`da + 1` on a tie. Verified
 * against a hand simulation of `a + ((b+c)+(d+e))` — fixed left-to-right
 * evaluation peaks at depth 4, the old formula answered 3 (an
 * under-allocation), this one answers 4. A leaf is 1 register; `relu()`
 * needs no extra one (it rewrites the value already on top in place). */
static uint32_t
fuse_max_depth(const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_IDENT || velo_ast_fuse_scalar_leaf_ok(n)) {
        /* A SCALAR LEAF costs exactly one register too — it is
         * pushed and consumed like any other operand. Tested through the
         * shared predicate so this sizing walk classifies a node the same way
         * build_fuse_steps does; an under-count here is an out-of-bounds
         * evaluator stack, which is the bug clang-tidy's ArrayBound analyzer
         * caught in this function's first version. */
        return 1;
    }
    if (n->kind == VELO_AST_CALL) {
        return fuse_max_depth(velo_ast_view_recv(n));
    }
    {
        uint32_t da = fuse_max_depth(n->a);
        uint32_t db = fuse_max_depth(n->b);
        uint32_t right_cost = db + 1;
        return da > right_cost ? da : right_cost;
    }
}

/* `<name> = <elementwise chain>` — a LET or a plain-`=` ASSIGN to a fresh
 * name, the VM's twin of codegen_stmt_fuse.c's
 * `lower_fused_bind` (both binding forms,
 * for the same reason its own doc gives: which one a program writes is a
 * `mut` away). Detects the SAME fusable shape via the SHARED predicate
 * (velo_ast_fuse_node_ok / _collect_leaves, ast.h) and, when it applies,
 * compiles a RUNTIME choice between the fused evaluation (one
 * double/int64 accumulator, narrowed ONCE — VELO_OP_TENSOR_FUSED_BINOP) and
 * the ordinary nested TENSOR_BINOP compile this function falls back to
 * (a fresh `compile_expr(co, rhs)`, so the unfused arm is never a
 * reimplementation that could itself drift from the tested ordinary path).
 *
 * @return false when @p rhs is not a fusable chain (the caller must still
 *         compile it, ordinarily); true when this function has already
 *         emitted code leaving the value on the stack (either arm, or a
 *         compile failure — the caller checks `co->failed` as usual).
 */
bool
compile_fused_bind(compiler_t *co, const velo_ast_node_t *rhs)
{
    const velo_ast_node_t *leaves[VELO_AST_FUSE_MAX_LEAVES];
    const velo_ast_node_t *scalars[VELO_AST_FUSE_MAX_LEAVES];
    size_t nleaves = 0;
    size_t nscalars = 0;
    int depth = 0;
    velo_fuse_step_t *steps = NULL;
    uint32_t nsteps = 0;
    uint32_t cap = 0;
    int32_t dtype;
    bool is_float;
    int recipe_idx;
    int jfalse;
    int jend;
    if (rhs == NULL || !velo_ast_fuse_node_ok(rhs, &depth) || depth < 2 ||
        !velo_ast_fuse_collect_leaves(rhs, leaves, &nleaves) || nleaves == 0 ||
        !velo_ast_fuse_collect_scalars(rhs, scalars, &nscalars)) {
        return false;
    }
    if (rhs->rtype == NULL || rhs->rtype->kind != VELO_LT_ARRAY ||
        rhs->rtype->ndim == 0 || rhs->rtype->ndim > VELO_TENSOR_MAX_RANK) {
        return false;
    }
    dtype = (int32_t)rhs->rtype->dtype;
    is_float = velo_dtype_class((velo_dtype_t)dtype) == VELO_DTYPE_CLASS_FLOAT;
    if (!build_fuse_steps(rhs, leaves, nleaves, scalars, nscalars, &steps,
                          &nsteps, &cap)) {
        free(steps);
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return true; /* co->failed is set; the caller must not compile rhs
                        again (that would be a double evaluation). */
    }
    recipe_idx = add_fuse_recipe(co, steps, nsteps, (uint32_t)nleaves,
                                 (uint32_t)nscalars, fuse_max_depth(rhs), dtype,
                                 is_float);
    if (recipe_idx < 0) {
        return true; /* co->failed already set by add_fuse_recipe; steps was
                        freed there. */
    }
    /* THE BROADCAST SCALARS GO FIRST, UNDERNEATH THE TENSOR LEAVES,
     * because VELO_OP_TENSOR_FUSE_TEST peeks the TOP `nleaves` slots
     * and must see only blocks — contiguity and shape agreement are questions
     * about a block. An int scalar in a float chain is widened here by the
     * same trailing I2F the scalar arithmetic path uses, so the evaluator
     * reads one field of the value and never its tag. */
    for (size_t i = 0; i < nscalars; i++) {
        compile_expr(co, scalars[i]);
        if (is_float && node_is_int(scalars[i])) {
            emit(co, VELO_OP_I2F, 0);
        }
    }
    for (size_t i = 0; i < nleaves; i++) {
        compile_expr(co, leaves[i]);
    }
    if (co->failed) {
        return true;
    }
    emit(co, VELO_OP_TENSOR_FUSE_TEST, (int32_t)nleaves);
    jfalse = emit_jump_if_false(co, 0);
    emit(co, VELO_OP_TENSOR_FUSED_BINOP, recipe_idx);
    jend = emit(co, VELO_OP_JUMP, 0);
    patch_jump(co, jfalse);
    /* The FALSE arm never reaches the fused opcode — the `nleaves` leaf
     * values FUSE_TEST peeked (rather than popped) are still on the stack
     * here, as are the `nscalars` broadcast operands beneath them, and all of
     * them are unused; drop them and re-compile the chain from scratch. Each
     * leaf is a bare IDENT or a literal (velo_ast_fuse_node_ok's own
     * requirement, scalar leaves included), so re-reading it is
     * side-effect-free — exactly what native's fused loop and unfused fallback
     * both already assume about a leaf. */
    for (size_t i = 0; i < nleaves + nscalars; i++) {
        emit(co, VELO_OP_POP, 0);
    }
    compile_expr(co, rhs);
    patch_jump(co, jend);
    return true;
}

/* The de-boxed int opcode for a binary/comparison operator, or -1 for an
 * operator with no typed int form (`/` is always float division). The caller
 * uses this only when BOTH operands are node_is_int(). */
int
binop_int_typed(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUS:
        return VELO_OP_ADD_INT;
    case VELO_TOK_MINUS:
        return VELO_OP_SUB_INT;
    case VELO_TOK_STAR:
        return VELO_OP_MUL_INT;
    case VELO_TOK_STARSTAR:
        return VELO_OP_POW_INT;
    case VELO_TOK_SLASHSLASH:
        return VELO_OP_FLOORDIV_INT;
    case VELO_TOK_PERCENT:
        return VELO_OP_MOD_INT;
    case VELO_TOK_AMP:
        return VELO_OP_BITAND_INT;
    case VELO_TOK_PIPE:
        return VELO_OP_BITOR_INT;
    case VELO_TOK_CARET:
        return VELO_OP_BITXOR_INT;
    case VELO_TOK_SHL:
        return VELO_OP_SHL_INT;
    case VELO_TOK_SHR:
        return VELO_OP_SHR_INT;
    case VELO_TOK_EQ:
        return VELO_OP_EQ_INT;
    case VELO_TOK_NE:
        return VELO_OP_NE_INT;
    case VELO_TOK_LT:
        return VELO_OP_LT_INT;
    case VELO_TOK_LE:
        return VELO_OP_LE_INT;
    case VELO_TOK_GT:
        return VELO_OP_GT_INT;
    case VELO_TOK_GE:
        return VELO_OP_GE_INT;
    default:
        return -1;
    }
}

/* The de-boxed float opcode for a binary/comparison operator, or -1 for one
 * with no typed float form (the bitwise operators are integer-only). The caller
 * uses this only when BOTH operands are node_is_float(). */
int
binop_float_typed(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUS:
        return VELO_OP_ADD_FLOAT;
    case VELO_TOK_MINUS:
        return VELO_OP_SUB_FLOAT;
    case VELO_TOK_STAR:
        return VELO_OP_MUL_FLOAT;
    case VELO_TOK_SLASH:
        return VELO_OP_DIV_FLOAT;
    case VELO_TOK_SLASHSLASH:
        return VELO_OP_FLOORDIV_FLOAT;
    case VELO_TOK_PERCENT:
        return VELO_OP_MOD_FLOAT;
    case VELO_TOK_STARSTAR:
        return VELO_OP_POW_FLOAT;
    case VELO_TOK_EQ:
        return VELO_OP_EQ_FLOAT;
    case VELO_TOK_NE:
        return VELO_OP_NE_FLOAT;
    case VELO_TOK_LT:
        return VELO_OP_LT_FLOAT;
    case VELO_TOK_LE:
        return VELO_OP_LE_FLOAT;
    case VELO_TOK_GT:
        return VELO_OP_GT_FLOAT;
    case VELO_TOK_GE:
        return VELO_OP_GE_FLOAT;
    default:
        return -1;
    }
}

/* Parse a non-NUL-terminated integer/float lexeme into a constant. */
bool
const_int(const char *s, uint32_t n, velo_lang_value_t *out)
{
    int64_t v;
    if (!velo_lang_parse_int_literal(s, n, &v)) {
        return false;
    }
    *out = velo_lang_int(v);
    return true;
}

bool
const_float(const char *s, uint32_t n, velo_lang_value_t *out)
{
    double v;
    if (!velo_lang_parse_float_literal(s, n, &v)) {
        return false;
    }
    *out = velo_lang_float(v);
    return true;
}

/* Parse a duration lexeme ([0-9]+(ms|us|ns|s)) into a whole-millisecond int
 * const; sub-ms units round up. The decode (and its overflow check)
 * is velo_lang_parse_duration_ms, shared with the C backend. */
bool
const_duration(const char *s, uint32_t n, velo_lang_value_t *out)
{
    int64_t ms;
    if (!velo_lang_parse_duration_ms(s, n, &ms)) {
        return false;
    }
    *out = velo_lang_int(ms);
    return true;
}

/* Is this READ/WRITE `tls` park call the BYTE-typed twin (`read_tls_bytes`
 * / `write_tls_bytes`)? Decided from the CALL's recorded
 * types -- the read's ok half, the write's data operand -- never from the
 * callee's name: any `@native[module="tls", name="read_tls"]` declaration
 * with a `bytes` ok half is the bytes twin whatever it is called. Feeds
 * ONLY VELO_TLS_STEP_IS_BYTES_BIT, which the VM reads for a fault MESSAGE;
 * the step itself is identical. A node with no recorded type
 * (unreachable) answers "str", the twins' own default. */
static bool
tls_park_call_is_bytes(const velo_ast_node_t *node, velo_nat_park_t pk)
{
    return (pk == VELO_NAT_PARK_TLS_READ || pk == VELO_NAT_PARK_TLS_WRITE) &&
           velo_ast_tls_call_is_bytes(node, pk == VELO_NAT_PARK_TLS_WRITE);
}

/* Compile @p node, then emit any eager int->float widening the checker recorded
 * on it (node->widen_float): a trailing VELO_OP_I2F converts the int result to
 * a float so a float-typed slot always receives a float-tagged value. Every
 * expression flows through here, so the conversion lands at whichever node was
 * marked (a LET rhs, a call argument, a returned expression, a container
 * element). */
/* Emit a resolved user-task call: bind args to the task at fns[@p fn], push
 * them, and emit the frame call (or an EXTERN_CALL for a body-less @extern).
 * Shared by a flat call (`f(x)`, fn from fn_lookup) and a dotted module call
 * (`m.f(x)`, fn from module_fn_lookup). @p callee names the task for
 * diagnostics; its `text` is the bare task name in both forms. */
void
compile_task_call_with_fn(compiler_t *co, const velo_ast_node_t *node,
                          const velo_ast_node_t *callee, int fn)
{
    /* A TIMED `read_tls`/`write_tls` or `handshake_tls`
     * MUST be intercepted BEFORE velo_ast_bind_call below:
     * `timeout` cannot be a real parameter name (it is a hard-reserved
     * token), so a trailing `timeout=<duration>` argument
     * has no slot in the declaration's own signature and bind_call would
     * reject it as an unmatched
     * keyword -- the identical reason typecheck_call.c's own bespoke read_tls/
     * write_tls arm exists (and runs first, so a non-genuine timed-shape call
     * -- a user's own shadow -- never reaches here with node->rtype pointing at
     * a TlsError it never asked for). Every OTHER TLS call shape (accept_
     * tls/connect_tls, and the UNTIMED read_tls/write_tls/handshake_tls) is
     * unaffected and falls through to the ordinary bind_call +
     * compile_bound_args path below, unchanged from before this slice. */
    if (node->items.count == 2 || node->items.count == 3) {
        int tnat = co->fns[fn].decl->b == NULL
                       ? velo_lang_meta_native_index(co->fns[fn].decl)
                       : -1;
        velo_nat_park_t tpk =
            tnat >= 0 ? velo_lang_native_at(tnat)->park : VELO_NAT_PARK_NONE;
        /* The kind's own operand count (handshake_tls takes the
         * session alone); a timed call is exactly one item more, and its last
         * item is the `timeout=` KWARG the checker already vetted. */
        size_t base =
            tpk == VELO_NAT_PARK_TLS_HANDSHAKE ? 1
            : (tpk == VELO_NAT_PARK_TLS_READ || tpk == VELO_NAT_PARK_TLS_WRITE)
                ? 2
                : 0;
        if (base != 0 && node->items.count == base + 1 &&
            node->items.items[base]->kind == VELO_AST_KWARG) {
            /* Push the session (+ max/data), THEN the timeout value -- the
             * SAME order the untimed path below pushes its own operands in,
             * plus the one extra. */
            for (size_t i = 0; i < base; i++) {
                compile_expr(co, node->items.items[i]);
            }
            bool may_be_none =
                compile_timeout_operand(co, node->items.items[base]->a);
            const struct velo_lang_type *rt = node->rtype;
            if (rt != NULL && rt->kind == VELO_LT_ERRUNION &&
                rt->sdecl != NULL) {
                int di = add_sdecl(co, rt->sdecl);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_tlserror = di;
            }
            note_rkind(
                co,
                emit_park(co, VELO_OP_TLS_STEP,
                          VELO_TLS_STEP_ARG(tpk, true,
                                            tls_park_call_is_bytes(node, tpk)) |
                              (may_be_none
                                   ? (int32_t)VELO_TLS_STEP_MAY_BE_NONE_BIT
                                   : 0),
                          node, -1),
                node_slot_kind(node));
            return;
        }
    }
    velo_bind_result_t res;
    char errbuf[128];
    /* RUNTIME (not NAME) on a binding error: the
     * name resolved fine, the arguments are the fault. */
    const velo_ast_node_t *at = node;
    if (velo_ast_bind_call(node, co->fns[fn].decl, 0, VELO_LANG_MAX_ARGS, &res,
                           errbuf, sizeof errbuf, &at) < 0) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, at, "%s", errbuf);
        return;
    }
    /* An `@extern` callee's arguments go in at the DESCRIPTOR's velo-facing
     * kinds (velo_lang_extern_arg_kinds: a handle parameter is its bare
     * HANDLE slot, so a None passed to one is the zero slot),
     * the arm reads the operand by the same column. */
    velo_lang_type_kind_t xkinds[VELO_EXTERN_MAX_PARAMS];
    const velo_lang_type_kind_t *xk = NULL;
    if (co->fns[fn].decl->b == NULL &&
        velo_lang_meta_native_index(co->fns[fn].decl) < 0) {
        int xi = extern_index_of(co->externs, co->nexterns, co->fns[fn].decl);
        size_t npushed = 0; /* the bound arguments the call pushes (an
                               Out[T] parameter's NULL entry pushes none) */
        for (int i = 0; i < res.nfixed; i++) {
            npushed += res.fixed[i] != NULL;
        }
        if (xi >= 0 &&
            velo_lang_extern_arg_kinds(&co->externs[xi], xkinds) == npushed) {
            xk = xkinds;
        }
    }
    compile_bound_args(co, &res, co->fns[fn].decl, 0, xk);
    /* A body-less task is implemented in C, and there are two kinds. A
     * `@native` one binds a row of the BUILT-IN registry — the same table
     * `len` and `abs` live in — so it is an ordinary VELO_OP_CALL_NATIVE with
     * no libffi involved, which is why it works where a host-symbol `@extern`
     * does not (MSVC, -DVELO_EXTERN=OFF). Checked FIRST because the `@extern`
     * arm below would otherwise claim every body-less task. */
    {
        int nat = co->fns[fn].decl->b == NULL
                      ? velo_lang_meta_native_index(co->fns[fn].decl)
                      : -1;
        if (nat >= 0 && velo_nat_park_is_tls(velo_lang_native_at(nat)->park)) {
            /* A PARKING row is a dedicated opcode, not a CALL_NATIVE:
             * the VM has to SUSPEND in the middle of it, and a
             * native `fn` returns a value rather than an outcome
             * (velo_nat_park_t's own doc carries the argument). The arguments
             * are already pushed in declaration order by compile_bound_args
             * above, which is exactly the stack shape bytecode.h documents for
             * each kind.
             *
             * Bake the `TlsError` decl the same way the SOCK_READ arm bakes the
             * ambient IoError, and for the same reason -- the VM holds no AST
             * to look a struct up by name. It comes from THIS CALLEE's own
             * declared union rather than from a name lookup: `TlsError` is an
             * ordinary module-declared `error struct`, not a reserved ambient
             * name, so a program is free to declare an unrelated struct of that
             * name and a by-name lookup could pick the wrong one. A call
             * with no recorded union (unreachable) leaves the
             * -1 default, and the VM keeps the failure a fault -- SOCK_READ's
             * own posture.
             */
            /* From the CALL's own recorded type, not the declaration's: the
             * call node is where the checker stamps the union it resolved
             * from the signature. (A body-less decl carried NO `rtype` when
             * this bake was written -- the first draft silently left
             * eu_tlserror at -1, which turned every TLS failure into a fault
             * on the checker-FULL path too. The decl carries
             * its declared return, but the call's type stays the source.) */
            const struct velo_lang_type *rt = node->rtype;
            if (rt != NULL && rt->kind == VELO_LT_ERRUNION &&
                rt->sdecl != NULL) {
                int di = add_sdecl(co, rt->sdecl);
                if (co->failed) {
                    return;
                }
                co->chunk->eu_tlserror = di;
            }
            velo_nat_park_t upk = velo_lang_native_at(nat)->park;
            /* An untimed write still has a deadline: the default, pushed as
             * the timed form's operand (`timeout=None` is none, 0 polls). */
            bool wdefault = upk == VELO_NAT_PARK_TLS_WRITE;
            if (wdefault) {
                emit(
                    co, VELO_OP_CONST,
                    add_const_int(co, VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS));
            }
            note_rkind(
                co,
                emit_park(co, VELO_OP_TLS_STEP,
                          VELO_TLS_STEP_ARG(upk, wdefault,
                                            tls_park_call_is_bytes(node, upk)),
                          node, -1),
                node_slot_kind(node));
            return;
        }
        if (nat >= 0) {
            /* Bake the arguments' STATIC kinds like every other CALL_NATIVE
             * site. A hard-coded offset 0 would point ctx.arg_kinds at some
             * OTHER call's kinds whenever the chunk has any — harmless for a
             * fn that ignores ctx, and a loaded gun for the next row whose fn
             * reads them to tell an int from a float. The BOUND arguments,
             * in the order they are pushed: a keyword's written item is its
             * KWARG node, in written order. */
            int koff =
                store_native_arg_kinds(co, res.fixed, NULL, (size_t)res.nfixed);
            if (co->failed) {
                return;
            }
            if (velo_nat_park_has_site(velo_lang_native_at(nat)->park)) {
                /* At a FILE PARK SITE it parks on its job, or yields between
                 * its steps: a park, keyed. */
                note_rkind(
                    co,
                    emit_park(co, VELO_OP_CALL_NATIVE,
                              VELO_NATIVE_ARG(koff, nat, (int)res.nfixed), node,
                              -1),
                    node_slot_kind(node));
                return;
            }
            emit_rk(co, VELO_OP_CALL_NATIVE,
                    VELO_NATIVE_ARG(koff, nat, (int)res.nfixed),
                    node_slot_kind(node));
            return;
        }
    }
    /* An `@extern` function (a body-less task) is called through libffi at
     * run time: emit VELO_OP_EXTERN_CALL over its binding, not a frame
     * call. The args are already pushed (compile_bound_args above). */
    if (co->fns[fn].decl->b == NULL) {
        int ext = extern_index_of(co->externs, co->nexterns, co->fns[fn].decl);
        if (ext < 0) {
            co_fail(co, VELO_ERROR_LANG_UNSUPPORTED, node,
                    "'@extern' function '%.*s' has no binding in this build",
                    (int)callee->text_len, callee->text);
            return;
        }
        /* argc is what was PUSHED — the velo-facing count. With `Out[T]`
         * parameters that is fewer than the C arity: an out consumes no
         * argument, and the callee supplies its value.
         *
         * Taken FROM THE DESCRIPTOR, which is the same object the marshaller's
         * arity check compares against, rather than re-derived by re-scanning
         * the declaration. The re-scan was a second copy of one rule keyed on
         * a different source, and the two could already disagree: a bare `Out`
         * with no `[T]` counts for velo_lang_extern_out_type but is not
         * recorded as an out by the descriptor builder, so only the checker's
         * "'Out' takes a single type" kept them in step. */
        const velo_lang_extern_desc_t *ed = &co->externs[ext];
        note_rkind(
            co,
            emit_park(co, VELO_OP_EXTERN_CALL,
                      VELO_EXTERN_ARG(ext, (int)(ed->nparams - ed->nouts -
                                                 ed->nemits - ed->narraylens)),
                      node, -1),
            node_slot_kind(node));
        return;
    }
    /* A generic task compiled into multiple specializations: route this
     * call to the one matching its argument types (else the plain slot). */
    int gen_slot = cc_resolve_call_slot(co->fns[fn].decl, node);
    if (co->fns[fn].decl->is_generator) {
        /* A generator called in EXPRESSION position (a List bind, len(),
         * a nested expr) is the eager driver: drive a fresh instance to
         * exhaustion and push the collected List. Only a direct for-in
         * (the FOR arm) pulls lazily. */
        emit_rk(co, VELO_OP_GEN_COLLECT, gen_slot >= 0 ? gen_slot : fn,
                node_slot_kind(node)); /* List[T], or `List[T] ! E` */
        return;
    }
    /* A destination call (the exit plan's ll_calls, MM v4 slice C): the
     * region it names for each of the callee's destination parameters,
     * above the arguments, which the CALL stores in its hidden locals. */
    const velo_lang_ll_call_t *lc =
        gen_slot < 0 ? velo_lang_exit_plan_ll_call(co->xplan, node) : NULL;
    if (lc != NULL && lc->callee != co->fns[fn].decl) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a destination call names another callee");
        return;
    }
    if (lc != NULL && !compile_ll_dest_regions(co, node, lc)) {
        return;
    }
    int call_at =
        emit_park(co, VELO_OP_CALL, gen_slot >= 0 ? gen_slot : fn, node, -1);
    if (lc != NULL && call_at >= 0) {
        co->chunk->code[call_at].flags |= VELO_INSTR_LL_DESTS;
    }
    if (node->par_fill && lc == NULL && gen_slot < 0 && call_at >= 0) {
        co->chunk->code[call_at].flags |= VELO_INSTR_PAR_FILL;
    }
}

/* The regions of destination call @p node (compiler_internal.h). */
bool
compile_ll_dest_regions(compiler_t *co, const velo_ast_node_t *node,
                        const velo_lang_ll_call_t *lc)
{
    for (int j = 0; j < VELO_LANG_LL_DEST_MAX && !co->failed; j++) {
        if (((lc->dests >> j) & 1u) == 0) {
            continue;
        }
        int src = lc->src[j];
        int32_t arg = src == VELO_LANG_LL_SRC_NONE ? -2
                      : src == VELO_LANG_LL_SRC_OWN
                          ? -1
                          : co->ll_dest_slot1[src] - 1;
        if (src >= 0 && co->ll_dest_slot1[src] <= 0) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "internal: a forwarded destination has no local");
            return false;
        }
        emit(co, VELO_OP_LL_DEST, arg);
    }
    return !co->failed;
}

/* Does compile_expr append an I2F after @p node (the checker's recorded
 * int->float widening)? widen_float is sticky and the checker also sets it on
 * a PROVISIONAL type during return-type inference: honour
 * it only when the node's final recorded type is really int, else a value that
 * ended up float would be converted a second time. Read at TWO sites, so one
 * predicate: compile_expr (emits the I2F) and pushed_value_kind (names the
 * kind the I2F leaves on the stack). */
bool
node_widens_on_push(const velo_ast_node_t *node)
{
    return node->widen_float && (node->rtype == NULL || node_is_int(node));
}

/* The STATIC SLOT kind of the value compile_expr(@p node) leaves on the
 * stack: the node's recorded type's slot kind (velo_lang_slot_kind_of_type:
 * an `@extern` handle is HANDLE, an unrecorded type ANY, a cell
 * -- what the operand holds), or FLOAT when compile_expr
 * widened it. */
velo_lang_type_kind_t
pushed_value_kind(const velo_ast_node_t *node)
{
    return node_widens_on_push(node)
               ? VELO_LT_FLOAT
               : (velo_lang_type_kind_t)node_slot_kind(node);
}

static void
compile_expr_one(compiler_t *co, const velo_ast_node_t *node)
{
    compile_expr_core(co, node);
    if (!co->failed && node_widens_on_push(node)) {
        emit(co, VELO_OP_I2F, 0);
    }
}

/* The most operands one CONCAT_STR_N takes. Kept small so a chain's operand
 * stack stays under the Debug kind lane's depth guard (vm_kinds.c
 * w_write_map): the reduction below holds at most STR_CHAIN_GROUP - 1 items
 * per level. */
enum { STR_CHAIN_GROUP = 32, STR_CHAIN_LEVELS = 8 };

/* Whether @p n heads a str `+` chain of three or more operands (its left
 * operand is itself a str `+` of two strs). */
static bool
is_str_chain_head(const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_BINARY || n->op != VELO_TOK_PLUS ||
        !node_is_string(n->a) || !node_is_string(n->b)) {
        return false;
    }
    const velo_ast_node_t *l = n->a;
    return l->kind == VELO_AST_BINARY && l->op == VELO_TOK_PLUS &&
           node_is_string(l->a) && node_is_string(l->b);
}

/* A left-associative str `+` chain of three or more operands compiles to a
 * tree of CONCAT_STR_N: operands are pushed left to right, and every
 * STR_CHAIN_GROUP items of one level fold into one item of the next, so each
 * byte is copied about log_G(N) times (nested CONCAT_STRs minted a pooled
 * intermediate per prefix, quadratic in the chain's bytes). Operands are
 * evaluated left to right, as the nested form does. An append chain
 * (`s = s + a + b`) folds what follows `s` and appends that to it.
 * @return true when @p top was such a chain (and is compiled). */
static bool
compile_str_chain(compiler_t *co, const velo_ast_node_t *top)
{
    if (!is_str_chain_head(top)) {
        return false;
    }
    size_t m = 0;
    const velo_ast_node_t *c = top;
    while (c->kind == VELO_AST_BINARY && c->op == VELO_TOK_PLUS &&
           node_is_string(c->a) && node_is_string(c->b)) {
        m++;
        c = c->a;
    }
    const velo_ast_node_t **spine =
        (const velo_ast_node_t **)malloc((m + 1) * sizeof *spine);
    if (spine == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, top, "out of memory");
        return true;
    }
    c = top;
    for (size_t i = 0; i < m; i++) {
        spine[i] = c;
        c = c->a;
    }
    /* Items on the stack per level; level l+1 items sit below level l. */
    int32_t cnt[STR_CHAIN_LEVELS] = {0};
    compile_expr(co, c); /* the leftmost operand */
    bool append = top->str_append;
    cnt[0] = append ? 0 : 1;
    for (size_t i = m; i-- > 0 && !co->failed;) {
        compile_expr(co, spine[i]->b);
        cnt[0]++;
        for (int l = 0; l + 1 < STR_CHAIN_LEVELS && cnt[l] == STR_CHAIN_GROUP;
             l++) {
            if (!co->failed) {
                emit(co, VELO_OP_CONCAT_STR_N, STR_CHAIN_GROUP);
            }
            cnt[l] = 0;
            cnt[l + 1]++;
        }
    }
    int32_t left = 0;
    for (int l = 0; l < STR_CHAIN_LEVELS; l++) {
        left += cnt[l];
    }
    if (!append && !co->failed &&
        velo_lang_exit_plan_value_placed(co->xplan, top)) {
        /* a long-lived store's value, built straight in its region (one
         * level-1 item when the chain folded to it: that is a copy) */
        emit(co, VELO_OP_LL_CONCAT,
             VELO_LL_ARG(left, ll_placed_dest_arg(co, top)));
    } else if (left > 1 && !co->failed) {
        emit(co, VELO_OP_CONCAT_STR_N, left);
    }
    if (append && !co->failed) {
        /* an append onto a stored place goes onto its long-lived buffer */
        emit(co, VELO_OP_APPEND_STR,
             velo_lang_exit_plan_value_placed(co->xplan, top)
                 ? VELO_LL_ARG(1, ll_placed_dest_arg(co, top))
                 : 0);
    }
    free((void *)spine);
    return true;
}

/* A flat chain (`a + b + c + ...`) is a BINARY node whose left operand is a
 * BINARY node, as deep as the chain is long; compiling it by recursion cost
 * ~2 KB of C stack a term. The spine is compiled
 * bottom-up in a loop instead: the leftmost operand first, then each node
 * with its left operand already on the stack (@c left_done makes the arm's
 * own compile_expr of that operand a no-op, so every arm keeps its exact
 * emission order). `in` evaluates its RIGHT operand first, so the walk
 * stops at an `in` and recurses there (an `in` cannot repeat without
 * parentheses, which count as nesting; only `==`/`!=` runs are capped at 15
 * in a row). */
static void
compile_expr_chain(compiler_t *co, const velo_ast_node_t *top)
{
    if (compile_str_chain(co, top)) {
        return;
    }
    size_t n = 0;
    const velo_ast_node_t *c = top;
    while (c->kind == VELO_AST_BINARY && c->op != VELO_TOK_KW_IN &&
           c->a->kind == VELO_AST_BINARY && !is_str_chain_head(c)) {
        n++;
        c = c->a;
    }
    const velo_ast_node_t **spine =
        (const velo_ast_node_t **)malloc((n + 1) * sizeof *spine);
    if (spine == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, top, "out of memory");
        return;
    }
    c = top;
    for (size_t i = 0; i < n; i++) {
        spine[i] = c;
        c = c->a;
    }
    compile_expr(co, c); /* the bottom node: its own left is not a spine */
    for (size_t i = n; i-- > 0 && !co->failed;) {
        co->left_done = spine[i]->a;
        compile_expr_one(co, spine[i]);
        co->left_done = NULL;
    }
    free((void *)spine);
}

/* The rewritten form of a struct operator chain: a dunder call whose
 * receiver is a dunder call, as deep as the chain is long. Compiled bottom-up
 * in a loop like compile_expr_chain: the innermost receiver first, then each
 * call with its receiver already on the stack (@c left_done). A method call
 * pushes its receiver before anything else, so the order is the recursion's;
 * an arm that did not consume @c left_done would leave the receiver behind,
 * which fails the compile instead of mislowering it. */
static void
compile_dunder_call_chain(compiler_t *co, const velo_ast_node_t *top)
{
    const velo_ast_node_t **chain = NULL;
    size_t n = 0;
    if (!velo_ast_dunder_chain_collect(top, &chain, &n)) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, top, "out of memory");
        return;
    }
    compile_expr(co, chain[n - 1]->a->a);
    for (size_t i = n; i-- > 0 && !co->failed;) {
        co->left_done = chain[i]->a->a;
        compile_expr_one(co, chain[i]);
        bool stranded = co->left_done != NULL && !co->failed;
        co->left_done = NULL;
        assert(!stranded);
        if (stranded) {
            co_fail(co, VELO_ERROR_LANG_TYPE, chain[i],
                    "internal: a dunder call did not compile its receiver "
                    "first");
        }
    }
    free((void *)chain);
}

void
compile_expr(compiler_t *co, const velo_ast_node_t *node)
{
    if (co->left_done == node) {
        co->left_done = NULL;
        return;
    }
    if (node->kind == VELO_AST_BINARY && node->op != VELO_TOK_KW_IN &&
        node->a != NULL && node->a->kind == VELO_AST_BINARY) {
        compile_expr_chain(co, node);
        return;
    }
    if (velo_ast_is_dunder_chain(node)) {
        compile_dunder_call_chain(co, node);
        return;
    }
    compile_expr_one(co, node);
}

/* THE T4b BELT on the VM side — the twin of ctype_of_type's in the C backend.
 *
 * A SYMBOLIC extent stands for a const-generic value parameter
 * and is erased by monomorphization: subst_tparams splices each instantiation's
 * folded literal over the IDENT naming it, so a CLONE's recorded shape is
 * ordinary constants. Reaching a backend with one means the front end handed
 * over a generic signature it should have cloned away — a COMPILER bug, not a
 * program error — and without this the two emitters below would push `-2` as a
 * length (ARRAY_NEW would take its dynamic branch and demand an argument that
 * does not exist; reshape would emit the negative as a constant extent).
 *
 * ASSERT FIRST ON A SAVED PREDICATE, THEN FAIL. Written the other way round the
 * assert is dead: co_fail sets `co->failed`, which the assert's own condition
 * would then satisfy. That is the park-count guard's recorded mistake, and it
 * shipped once.
 *
 * Both of the VM's shape readers call this; the C backend needs only one site
 * because ctype_of_type is a single funnel and the VM has no equivalent.
 *
 * @return true when a symbolic shape was found (the caller stops). */
bool
shape_reached_backend_symbolic(compiler_t *co, const velo_ast_node_t *node)
{
    const bool symbolic = velo_lang_type_has_dim_var(node->rtype);
    assert(!symbolic && "a symbolic dimension reached the VM compiler");
    if (symbolic) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a symbolic dimension reached code generation");
    }
    return symbolic;
}
