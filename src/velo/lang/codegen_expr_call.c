/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering, calls: lower_expr_call asks the builtin tiers in
 * order; what none of them claims is a task, method, dispatch or extern call,
 * built by lower_call_general. A struct constructor and a call through a
 * function value live here too. */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h> /* strlen (the fatal guard's path) */

#include "velo/arena.h" /* the C-expression AST is bump-allocated */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h" /* cg_fault_blame, LL placement */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h"      /* VELO_LANG_LL_SRC_NONE, _DEST_MAX */
#include "velo/lang/exit_plan.h"   /* velo_lang_ll_call_t */
#include "velo/lang/extern_ffi.h"  /* fixed-width field classification */
#include "velo/lang/extern_plan.h" /* the callee's recorded plan */
#include "velo/lang/meta.h"
#include "velo/lang/native.h" /* velo_lang_native_at (@native rows) */
#include "velo/lang/type.h"
#include "velo/types.h"

/* A constructor argument's field ctype under the instantiation the ctor
 * builds: `b: List[Tuple[S, T]]` has a ctype only once T is bound. */
static cg_ctype_t
ctor_field_ctype(const cg_t *cg, const velo_ast_node_t *sd,
                 const struct velo_lang_type *inst, const velo_ast_node_t *f)
{
    const struct velo_lang_type *r = tsubst_deep(inst);
    if (!type_is_concrete(r)) {
        return field_ctype(cg, sd, inst, f);
    }
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sd, r, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    cg_ctype_t ct = field_ctype(cg, sd, r, f);
    tsubst_restore(save);
    return ct;
}

/* A channel `recv` is a PARK; only the async emitters lower it
 * (emit_async_recv_park). Reaching the sync expression lowerer means a
 * gate admitted one where no state machine exists — fail loudly rather
 * than walking on, which NULL-dereferenced in velo_ast_bind_call (the
 * callee resolves to no task decl) and SEGFAULTED the compiler. Found
 * by the slice-2 review through a Domain-body recv-first `while`; the
 * gate hole itself is closed in native_park_loop_ok, and this is the
 * net for the next one. */
static cx_node_t *
lower_call_stray_recv(cg_t *cg, const velo_ast_node_t *n)
{
    cg_fail(cg, n, VELO_CG_UNSUPPORTED,
            "a channel recv reached the synchronous expression "
            "lowerer (it lowers only as a park)");
    return cx_text(cg, "");
}

/* @p call behind the recursion guard when @p guard:
 * `(velo_cg_call_depth(velo__err), <call>)`, or in the fatal form
 * (cg_t.native_depth_fatal)
 * `(velo_stack_floor_reached() ? (velo_lang_call_depth_end("<path>", L, C),
 * <zero>) : <call>)` naming the calling statement, in its own module's file.
 * The fatal form is a CONDITIONAL CALL, not a guard statement ahead of it: the
 * end function is out of line and not `_Noreturn` (fault_print.h), so the
 * guarded path reaches the function's exit as far as the compiler can tell and
 * `-Werror=infinite-recursion` accepts an unconditionally self-recursive task.
 * The gate keeps the fatal form out of a program with a guard point that has no
 * statement of its own (program_refuses_fatal_guard), so none reaches here. */
static cx_node_t *
lower_call_depth_guarded(cg_t *cg, const velo_ast_node_t *call_node, bool guard,
                         cx_node_t *call)
{
    if (!guard) {
        return call;
    }
    cx_node_t *wrap = cx_seq(cg);
    if (cg->native_depth_fatal) {
        const char *path = NULL;
        const velo_ast_node_t *at =
            cg_fault_blame(cg, cg->cur_fault_mod, cg->cur_fault_node, &path);
        /* ASSERT FIRST, THEN cg_fail (the park-count check's order). */
        bool placed = at != NULL || cg->failed;
        assert(placed);
        if (!placed) {
            cg_fail(cg, call_node, VELO_CG_UNSUPPORTED,
                    "internal: a fatal recursion guard with no statement");
            return call;
        }
        if (at == NULL) {
            return call;
        }
        cx_push(cg, wrap,
                cx_text(cg, "(velo_stack_floor_reached() ? "
                            "(velo_lang_call_depth_end("));
        if (path != NULL) {
            cx_push(cg, wrap,
                    cx_copy_n(cg, CX_CSTR, path, (uint32_t)strlen(path)));
        } else {
            cx_push(cg, wrap, cx_text(cg, "NULL"));
        }
        cx_push(cg, wrap, cx_textf(cg, ", %u, %u), ", at->line, at->col));
        /* The dead arm's value, typed as the call's: both arms of the
         * conditional must agree (the typed zero every fault edge uses). */
        cg_ctype_t rct = ctype_of(call_node);
        if (rct == CT_VOID || expr_is_none_typed(call_node)) {
            cx_push(cg, wrap, cx_text(cg, "(void)0"));
        } else {
            cx_push(cg, wrap,
                    cx_delegate2(cg, cx_emit_native_zero, cg->cur_fault_mod,
                                 nominal_decl(call_node->rtype), NULL,
                                 call_node->rtype, (int)rct, NULL));
        }
        cx_push(cg, wrap, cx_text(cg, ") : "));
        cx_push(cg, wrap, call);
        cx_push(cg, wrap, cx_text(cg, ")"));
        return wrap;
    }
    cx_push(cg, wrap, cx_text(cg, "(velo_cg_call_depth(velo__err), "));
    cx_push(cg, wrap, call);
    cx_push(cg, wrap, cx_text(cg, ")"));
    return wrap;
}

/* Calling a function value `f(a0, a1, ...)`:
 * `velo_cgcall_<m>(ctx..., f, a0, a1)`, the signature's call helper
 * (emit_fn_typedefs), which reads the record pointer ONCE -- its own
 * parameter -- and dispatches through the record's typed fn, passing
 * the record itself as `velo__self`. Any arity, each argument
 * position-equal to its parameter, a struct or None wrapped into a sum /
 * protocol parameter, or an int into a float one (call_value_args_match,
 * which the gate read). The callee and the arguments are SEQUENCED in the
 * VM's order (the callee first, then each argument left to right:
 * compile_expr's CALL_VALUE push order) through the shared sequencer whenever
 * one of them has an effect, so any callee expression -- an index, a call, a
 * field read -- lowers. */
static cx_node_t *
lower_call_func_value(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    if (!call_value_args_match(cg, n)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a call through a function value reached "
                "the emitter with arguments the gate did not match");
        return cx_text(cg, "");
    }
    int fi = fn_sig_index(cg, n->a->rtype);
    if (fi < 0) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a call through a function value whose "
                "type was never registered");
        return cx_text(cg, "");
    }
    size_t cnt = n->items.count + 1;
    cx_node_t **cvvals =
        (cx_node_t **)velo_arena_alloc(&cg->cx_arena, cnt * sizeof *cvvals);
    if (cvvals == NULL) {
        cg_fail(cg, n, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory lowering a call through a value");
        return cx_text(cg, "");
    }
    /* The callee plain; an argument lowered to its parameter's ctype (a
     * struct wraps into a sum / protocol slot), temp typed likewise. */
    const struct velo_lang_type *cvft = tsubst_resolve(n->a->rtype);
    cg_seq_item_t *cvitems =
        (cg_seq_item_t *)velo_arena_alloc(&cg->cx_arena, cnt * sizeof *cvitems);
    if (cvitems == NULL) {
        cg_fail(cg, n, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory lowering a call through a value");
        return cx_text(cg, "");
    }
    cvitems[0] = cg_seq_plain(cg, mod, n->a);
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *arg = n->items.items[i];
        const struct velo_lang_type *pt = tsubst_resolve(cvft->elems[i]);
        cg_ctype_t pct = ctype_of_type(pt);
        /* the else arm is reached only for a struct or None into a cgproto
         * slot and an int into a float one (call_value_args_match) */
        if (pct == ctype_of(arg)) {
            cvitems[i + 1] = cg_seq_plain(cg, mod, arg);
        } else {
            cvitems[i + 1] = (cg_seq_item_t){
                arg, lower_native_expr_to_t(cg, mod, arg, pct, pt), pct,
                nominal_decl(pt), pt};
        }
    }
    cx_node_t *cvpre = NULL;
    if (!cg_seq_group(cg, n, cvitems, cnt, &cvpre)) {
        return cx_text(cg, "");
    }
    for (size_t i = 0; i < cnt; i++) {
        cvvals[i] = cvitems[i].value;
    }
    cx_push(cg, seq,
            cx_textf(cg, "velo_cgcall_%s(velo__arena", cg->fnsigs[fi].mangle));
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, ", velo__files"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, ", velo__chans"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq, cx_text(cg, ", velo__sockets"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, ", velo__err"));
    }
    for (size_t i = 0; i < cnt; i++) {
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, cvvals[i]);
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    /* A guard point always: a cycle through it is invisible statically. */
    return lower_call_depth_guarded(cg, n, cg_call_needs_depth_guard(cg, n),
                                    cg_seq_finish(cg, cvpre, seq));
}

/* A stray channel recv, and a call through a function value. */
static cx_node_t *
lower_call_value_forms(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (node_is_chan_recv(n)) {
        return lower_call_stray_recv(cg, n);
    }
    if (ctype_of(n->a) == CT_FUNC) {
        return lower_call_func_value(cg, mod, n);
    }
    return NULL;
}

/* One constructor field's value @p arg at field ctype @p fct; a `str` field
 * of a constructor built in long-lived region @p ll (NULL: in scratch) is
 * copied there. */
static cx_node_t *
ctor_field_value(cg_t *cg, uint16_t amod, const velo_ast_node_t *arg,
                 cg_ctype_t fct, const struct velo_lang_type *ftt,
                 const char *ll)
{
    cx_node_t *v = lower_native_expr_to_t(cg, amod, arg, fct, ftt);
    if (ll == NULL || fct != CT_STRING) {
        return v;
    }
    cx_node_t *dup = cx_seq(cg);
    cx_push(cg, dup, cx_textf(cg, "velo_cgstr_dup(%s, ", ll));
    cx_push(cg, dup, v);
    cx_push(cg, dup, cx_text(cg, ")"));
    return dup;
}

/* Struct construction `Name(f0, …)` -> the generated constructor, which
 * arena-allocates and returns the by-pointer struct. */
static cx_node_t *
lower_call_struct_ctor(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* Dispatch to the specialization for this construction's instance
     * type (n->rtype), matching the mangled ctor definition. */
    const velo_ast_node_t *sd = nominal_decl(n->rtype);
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_ctor_cname, mod, sd, NULL, n->rtype, 0, NULL));
    /* A long-lived store's constructor is BUILT in its long-lived region
     * (MM v4 T2; a destination's in a helper, slice C): the record is
     * allocated there and each `str` field copied there; the walk admitted
     * only words, strs, shared values and nested built constructors
     * (escape_region.c's ctor_built). */
    const char *built =
        cg_value_placed_long_lived(cg, n) ? cg_placed_ll_arena(cg, n) : NULL;
    cx_push(cg, seq,
            cx_textf(cg, "(%s", built != NULL ? built : "velo__arena"));
    /* The ctor definition takes ALL fields, so field DEFAULTS are
     * filled here: a supplied arg per leading field, then each omitted
     * trailing field's default (`field->b`). A default is lowered in
     * the STRUCT's module (`sd->mod_id`), not the construction site's:
     * a default that calls or names a symbol resolves that name by
     * module at lowering time, so an importer with a same-named symbol
     * would otherwise bind the wrong one — the same `cur_mod` switch
     * the VM does. */
    size_t nf = sd != NULL ? sd->items.count : n->items.count;
    /* LEFT-TO-RIGHT SEQUENCING for EVERY field the constructor call
     * emits — a supplied argument AND an omitted field's DEFAULT
     * alike. The VM fills a constructor's fields in one
     * pass over field INDEX 0..nf-1 (compiler.c's struct-construction
     * arm: `compile_expr` on the supplied arg or, once the supplied
     * arguments run out, on the field's own default, in that same
     * ascending order — never interleaved any other way, since
     * check_field_defaults requires every defaulted field to form a
     * TRAILING run). The call site here re-evaluates each omitted
     * field's default expression at every construction (see the
     * comment above this loop), so a default with a visible effect is
     * exactly as much at risk as a written argument: `Boxed()` with
     * two effectful defaults must print the VM's `n 1`/`n 2`, and
     * defaults spliced straight into the ctor call's own argument
     * list would take C's unspecified call-arg order. Sequencing
     * on `nf` (every field) rather than `n->items.count` (only the
     * supplied ones) is what closes that gap: a single supplied
     * argument beside an effectful trailing default (`Boxed(x)`, one
     * field written, one defaulted) is exactly as at risk. */
    bool ctor_effect = false;
    for (size_t i = 0; !ctor_effect && i < nf; i++) {
        const velo_ast_node_t *fa =
            i < n->items.count ? n->items.items[i] : sd->items.items[i]->b;
        ctor_effect = node_has_call(fa);
    }
    bool ctor_seq = cg->arg_seq_active && nf >= 2 && ctor_effect;
    cx_node_t *cpre = ctor_seq ? cx_seq(cg) : NULL;
    bool cpre_used = false;
    for (size_t i = 0; i < nf; i++) {
        cx_push(cg, seq, cx_text(cg, ", "));
        bool omitted = i >= n->items.count;
        const velo_ast_node_t *arg =
            omitted ? sd->items.items[i]->b : n->items.items[i];
        /* Reader 6, through the one predicate: keyed on the field
         * node's identity rather than the omitted INDEX, so it states
         * the same rule the other readers do. */
        uint16_t amod =
            bound_arg_mod(sd != NULL ? sd->items.items[i] : NULL, arg, sd, mod);
        /* Coerce a struct arg into a SUM / protocol field slot (wrap it
         * as a {tag, obj} velo_cgproto) — lower_native_expr_to is a
         * no-op for every other field type. Without it a `Box(A(1))`
         * where the field is `type T = A | B` passes a `struct
         * velo_user_A *` where a velo_cgproto is expected (uncompilable
         * C). */
        /* The FIELD's ctype through field_ctype -- the one rule the
         * struct definition's member spelling reads. Through its
         * extern-scalar branch a `float` annotation is CT_FLOAT (and
         * a `bool` one CT_INT, the member's own `int64_t`); the bare
         * annotation_ctype read answers CT_OTHER for
         * a scalar annotation (no recorded rtype), which would declare
         * the sequencing temp below `int64_t` and truncate a FLOAT
         * argument hoisted beside an effectful one (`F(x, G(1))`
         * with x = 2.5). The
         * ctor's recorded type is the instantiation (a method-less
         * generic's `Box(2.5)` hoisted the same way). */
        cg_ctype_t fct =
            sd != NULL ? ctor_field_ctype(cg, sd, n->rtype, sd->items.items[i])
                       : ctype_of(arg);
        /* a `T | None` field's None is named by the field's type */
        const struct velo_lang_type *ftt =
            sd != NULL ? field_type(sd, n->rtype, sd->items.items[i]) : NULL;
        if (ctor_seq && !cg_arg_is_const_literal(arg)) {
            /* Typed from the argument coerced to the field ctype: a
             * scalar/list/str field ignores the struct; a struct field
             * takes the arg's own struct (the checker proved it that
             * type); a sum/protocol field is CT_PROTOCOL, which
             * emit_native_type spells velo_cgproto regardless. An optional
             * field's temp is named by the field's own type: the
             * argument's type names no velo_cgopt_*. */
            const char *tn = cg_arg_temp_new(
                cg, fct, expr_struct(arg),
                (fct == CT_OPTIONAL || fct == CT_ERRUNION) && ftt != NULL
                    ? ftt
                    : arg->rtype);
            if (tn == NULL) {
                return cx_text(cg, "");
            }
            cg_arg_temp_emit(cg, cpre, seq, tn,
                             ctor_field_value(cg, amod, arg, fct, ftt, built));
            cpre_used = true;
        } else {
            cx_push(cg, seq, ctor_field_value(cg, amod, arg, fct, ftt, built));
        }
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    if (cpre_used) {
        cx_node_t *wrap = cx_seq(cg);
        cx_push(cg, wrap, cx_text(cg, "("));
        cx_push(cg, wrap, cpre);
        /* `seq` is the CHILD (the built constructor call), pushed into
         * the `wrap` sequence; the arguments are not swapped. */
        // NOLINTNEXTLINE(readability-suspicious-call-argument)
        cx_push(cg, wrap, seq);
        cx_push(cg, wrap, cx_text(cg, ")"));
        return wrap;
    }
    return seq;
}

/* A struct constructor. */
static cx_node_t *
lower_call_constructors(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (is_struct_ctor(cg, n)) {
        return lower_call_struct_ctor(cg, mod, n);
    }
    return NULL;
}

/* One general call being built, shared by the steps of lower_call_general. A
 * struct, not parameters: the callee's classification below is read by nearly
 * every step, and first, pre_used and seq are written by them in turn. */
typedef struct call_site {
    bool is_method;   /* a struct, enum or protocol receiver is `self` */
    bool is_dispatch; /* is_method through a protocol */
    bool is_native_call;
    bool is_extern_call; /* an `@extern` or `@native` body-less callee */
    bool is_extern_nrt;
    bool native_ret_str;
    bool extern_wrap;
    bool extern_wrap_arena;
    bool extern_wrap_err;
    bool extern_bool_ret;
    /* A direct C call (no wrapper) a World refuses: it lowers as
     * `(<refused> ? 0 : <call>)`, after its arguments
     * (extern_world_refused_call). */
    bool extern_refused_direct;
    bool needs_seq; /* the arguments hoist into `pre` in source order */
    bool pre_used;
    bool first; /* no argument written yet: the next one takes no ", " */
    int native_row;
    size_t param_off; /* self's slot in a method signature */
    const velo_ast_node_t *recv;
    const velo_ast_node_t *msdecl;
    const velo_ast_node_t *plain_callee;
    const velo_ast_node_t *sig;
    const velo_lang_extern_decl_plan_t *xdp;
    /* The call names regions for the callee's destination parameters (the
     * exit plan's ll_calls): it goes through the callee's `velo_lld_`
     * entry, which takes one after `velo__arena` per parameter. */
    const velo_lang_ll_call_t *ll_call;
    cx_node_t *seq; /* the call expression */
    cx_node_t *pre; /* the comma-sequenced temp assignments */
    /* Keywords written out of parameter order (velo_ast_bind_eval_order):
     * each bound unit's temp assignments collect in unit_pre[unit] and join
     * `pre` in evaluation order, `order[0..norder)`, once every argument is
     * lowered. */
    bool reorder;
    int norder;
    int order[VELO_AST_BIND_UNITS];
    cx_node_t *unit_pre[VELO_AST_BIND_UNITS];
} call_site_t;

/* Where bound unit @p u's temp assignments go: `pre` itself, or the unit's
 * own run when the call reorders (call_site_t.reorder). */
static cx_node_t *
call_pre(cg_t *cg, call_site_t *cs, int u)
{
    if (!cs->reorder) {
        return cs->pre;
    }
    if (cs->unit_pre[u] == NULL) {
        cs->unit_pre[u] = cx_seq(cg);
    }
    return cs->unit_pre[u];
}

/* A direct `@extern` call's C arguments, buffered and announced to the extern
 * plan's recorder after the loop: an argument may itself be a direct extern
 * call, whose own lowering announces first. */
typedef struct call_xrec {
    bool on;
    uint32_t count;
    int kind[VELO_AST_BIND_MAX + 2];
    size_t param[VELO_AST_BIND_MAX + 2];
} call_xrec_t;

/* Classify the callee: method, dispatch, task, `@native` row or `@extern`, and
 * how each C form is reached. */
static void
call_site_resolve(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                  call_site_t *cs)
{
    /* A dotted module callee (`m.f(x)`) is a plain task call, not a
     * method — so it is NOT is_method, and plain_callee resolves it
     * through the module. The emitted symbol is the resolved decl's
     * (emit_user_name qualifies by its mod_id), identical to a flat
     * call. */
    cs->is_method =
        n->a->kind == VELO_AST_ATTR && n->a->aux != VELO_AST_ATTR_MODULE_MEMBER;
    cs->recv = cs->is_method ? n->a->a : NULL;
    cs->is_dispatch = cs->is_method && ctype_of(cs->recv) == CT_PROTOCOL;
    /* callee_method_owner_decl resolves BOTH a struct receiver (via
     * the checker's struct-index annotation) and an enum receiver
     * (via its recorded type's decl pointer — an enum is
     * never monomorphized, so no index indirection is needed there).
     * ONE resolver, so the gate (codegen_gate.c's method-call arm,
     * through callee_method_decl) and this emitter cannot disagree
     * about which declaration owns a call's method. */
    cs->msdecl = cs->is_method ? callee_method_owner_decl(cg, n) : NULL;
    /* A plain call whose callee is an `@extern` function lowers to a
     * DIRECT call of the C symbol (`name=`), with none of velo's
     * runtime-prefix arguments (arena / files / err) — the header
     * declares an ordinary C function taking only the user arguments.
     */
    cs->plain_callee = (!cs->is_method && !cs->is_dispatch)
                           ? callee_task_decl(cg, mod, n)
                           : NULL;
    /* A `@native` callee is C too, and takes the SAME argument
     * convention as an extern (only the user arguments — no arena /
     * files / err prefix), so it rides `is_extern_call` for all of
     * that. It differs in one place only: the NAME comes from the
     * registry row's cname, not from an `@extern` name= that a native
     * declaration does not have. Getting this wrong is silent — the
     * extern emitter finds no meta, writes nothing, and the call
     * collapses to its own argument, which compiles and returns the
     * wrong answer. (Measured: `popcount(255)` emitted as `(255)`.) */
    /* `b == NULL` is part of the CONDITION, not an assumption the
     * checker guarantees elsewhere: the emitter must not be able to
     * take an arm the checker does not permit. Without it a bodied
     * `@native` reached this path and emitted a direct call WITH the
     * runtime-prefix arguments (`b != NULL` leaves is_extern_call
     * false), which does not compile. */
    cs->native_row = (cs->plain_callee != NULL && cs->plain_callee->b == NULL)
                         ? velo_lang_meta_native_index(cs->plain_callee)
                         : -1;
    cs->is_native_call = cs->native_row >= 0;
    cs->is_extern_call =
        cs->plain_callee != NULL && cs->plain_callee->b == NULL;
    /* A `str`-RETURNING `@native` row takes the arena FIRST, and it is
     * the one exception to the `is_extern_call` argument convention
     * just named (D2 slice 3). The reason is the same one the
     * str-returning `@extern` WRAPPER has: the C function must MINT a
     * `velo_cgstr`, and with no arena to put it in the only storage it
     * could own is a static or a per-thread buffer the next call
     * clobbers — while the VM's arm hands back a fresh pooled copy.
     * `a = f(0); b = f(1);` would then leave `a` reading `b`'s bytes
     * natively and not on the VM, which is the backend-divergence class
     * this project pays most for.
     *
     * KEYED ON THE RETURN KIND, not on a per-row opt-in column: one
     * rule means the emitter and every row's prototype have no second
     * axis to drift on, and a row that disagreed would fail to COMPILE
     * the generated C (velo/lang/velolang.h states the convention for
     * the one pre-existing str row, which ignores the argument). */
    /* A row minting bytes or a declared Array takes it too, for the same
     * reason. */
    cs->native_ret_str =
        cs->is_native_call &&
        (velo_lang_native_at(cs->native_row)->ret_kind == VELO_NAT_RET_STR ||
         velo_lang_native_at(cs->native_row)->ret_kind == VELO_NAT_RET_BYTES ||
         velo_lang_native_at(cs->native_row)->ret_kind ==
             VELO_NAT_RET_DECLARED_ARRAY);
    /* A runtime="noreturn" extern call routes to its velo_extnrt_
     * dispatch wrapper (S7a) — the direct symbol would run the
     * mainloop INLINE on this scheduler forever, the exact stall
     * the declaration exists to prevent. The wrapper takes the
     * fault latch first (a dispatch can fail: pool empty). */
    velo_lang_meta_extern_t nrt_ext;
    cs->is_extern_nrt = cs->is_extern_call &&
                        velo_lang_meta_extern(cs->plain_callee, &nrt_ext,
                                              NULL) == VELO_SUCCESS &&
                        nrt_ext.runtime == VELO_LANG_EXTERN_RT_NORETURN;
    /* An extern call that marshals (a native struct param, or a str
     * param/return) goes through its velo_extwrap_ wrapper rather than
     * the C symbol directly; a str-returning wrapper also takes the
     * arena as its leading argument (to allocate the copied string). */
    cs->extern_wrap = cs->is_extern_call && !cs->is_native_call &&
                      extern_needs_wrapper(cg, mod, cs->plain_callee);
    cs->extern_wrap_arena = cs->extern_wrap && extern_wrapper_takes_arena(
                                                   cg, mod, cs->plain_callee);
    /* A wrapper that can refuse takes the fault latch FIRST: an
     * `Array[U8]` argument's refuses a strided view rather than
     * degrading, and a World refuses the call itself. Keyed on the SAME
     * predicate the wrapper's own signature reads
     * (extern_wrapper_takes_err), because these two are the drift pair
     * codegen_extern.c's `extern_has_*` comments warn about. */
    cs->extern_wrap_err =
        cs->extern_wrap && extern_wrapper_takes_err(cg, cs->plain_callee);
    /* A bool C RETURN normalizes AT THE CALL EXPRESSION: the C
     * boolean contract is nonzero, not 1 (glibc's isalpha(65) is
     * 1024), and only an assignment into a C `bool` local would
     * normalize implicitly — a DIRECT use (`_isalpha(c) == True`,
     * a printed call) compared the raw value and diverged from the
     * VM (probe-measured, T-BOOL). Wrapping `(call != 0)` makes
     * every context see 0/1, exactly what the VM's != 0 arm
     * yields. Applies to the wrapper form too (it returns the raw
     * int64) — but NOT to an Out[T]-carrying declaration, whose
     * velo-facing call returns the derived TUPLE struct, where
     * `!= 0` is not even valid C: the wrapper's own `bool` member
     * assignment normalizes there (review Blocker — the gboolean
     * rider generates exactly that shape). And not to a `@native`
     * row: its C function returns a real C `bool`, already 0/1. */
    /* The callee's RECORDED @extern plan: its
     * return and each argument's slot, the answer the wrapper and
     * the VM's descriptor read too. NULL for a `@native` row or a
     * coroutine extern (no C slots). */
    cs->xdp = cs->is_extern_call && !cs->is_native_call
                  ? cg_extplan(cg, cs->plain_callee)
                  : NULL;
    if (cs->xdp != NULL && cs->xdp->coroutine) {
        cs->xdp = NULL;
    }
    cs->extern_bool_ret = cs->xdp != NULL && cs->xdp->nouts == 0 &&
                          cs->xdp->ret.kind == VELO_EXTERN_BOOL;
    cs->extern_refused_direct =
        cs->xdp != NULL && !cs->extern_wrap && !cs->is_extern_nrt &&
        cs->xdp->runtime == VELO_LANG_EXTERN_RT_INLINE &&
        extern_world_refusable(cg, cs->plain_callee);
}

/* The C name the call goes through, with the bool normalisation's opening
 * paren. */
static void
call_push_callee(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                 call_site_t *cs)
{
    if (cs->extern_bool_ret) {
        cx_push(cg, cs->seq, cx_text(cg, "("));
    }
    if (cs->is_extern_nrt) {
        cx_push(cg, cs->seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, mod, cs->plain_callee,
                             "velo_extnrt_", NULL, 0, NULL));
    } else if (cs->extern_wrap) {
        /* The CALLEE's declaration, not the call's text — the wrapper
         * is a user-derived name like any other, and two modules may
         * now each declare a wrapper-needing `@extern task slen`. */
        cx_push(cg, cs->seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, mod, cs->plain_callee,
                             "velo_extwrap_", NULL, 0, NULL));
    } else if (cs->is_native_call) {
        /* The registry row's C function — the SAME one the VM calls
         * through its fn pointer, which is what makes a divergence
         * between the backends inexpressible here.
         *
         * THE NULL BELT. Not every row HAS a C function:
         * a PARKING row's `cname` is NULL by construction (native.c),
         * because both backends lower it as a two-phase state machine
         * instead — and `cx_text` BORROWS its argument straight into
         * a strlen. That NULL reached here through a `match` subject
         * the gate admitted, and the C backend SEGFAULTED on a
         * perfectly ordinary program.
         *
         * The real fix is upstream and twofold: the admitted park
         * positions are hoisted through emit_async_tls_park_into (a
         * binding, a `match` subject) and every other position now
         * declines by name at native_expr_ok's own parking arm. This
         * is the BELT under both — a gate that ever admits a
         * symbol-less row again must produce a loud, positioned
         * failure rather than a crash. Keyed on the field the push
         * actually reads, not on the park enum beside it, so it
         * covers any future row that omits a `cname` for a reason
         * this file has never heard of. */
        const char *native_cname = velo_lang_native_at(cs->native_row)->cname;
        if (native_cname != NULL) {
            cx_push(cg, cs->seq, cx_text(cg, native_cname));
        } else {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "internal: a '@native' row with no C function "
                    "reached an expression position (it lowers only "
                    "as a park)");
        }
    } else if (cs->is_extern_call) {
        cx_push(cg, cs->seq,
                cx_delegate(cg, cx_emit_extern_lit, mod, cs->plain_callee));
    } else if (cs->is_dispatch) {
        /* The PROTOCOL's declaration (off the receiver's type), so the
         * dispatch helper's definition and this call agree on the
         * module — two modules may each declare a `protocol Shape`. */
        const velo_ast_node_t *pdecl = cs->recv->rtype->sdecl;
        cx_push(cg, cs->seq,
                cx_member_cname(cg, "velo_dispatch_", mod, pdecl, n->a->text,
                                n->a->text_len));
    } else {
        if (cs->msdecl != NULL) {
            /* a method call on a struct receiver names regions for its
             * destination parameters (`self` among them) as a task call
             * does, through the method's `velo_lld_` entry */
            cs->ll_call = cg_ll_call(cg, n);
            if (cs->ll_call != NULL &&
                (cs->ll_call->callee !=
                     method_of(cs->msdecl, n->a->text, n->a->text_len) ||
                 cg_task_ll_dests(cg, cs->ll_call->callee) !=
                     cs->ll_call->dests)) {
                cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                        "internal: a method call's long-lived destinations "
                        "do not match its method's");
                cs->ll_call = NULL;
            }
            cx_push(cg, cs->seq,
                    cx_member_cname(
                        cg, cs->ll_call != NULL ? "velo_lld_" : cg->user_prefix,
                        mod, cs->msdecl, n->a->text, n->a->text_len));
        } else if (cs->plain_callee != NULL) {
            /* The CALLEE's declaration, not the call's text: a call
             * site spells a name, the declaration owns it. Re-deriving
             * it here is how a definition and its call site come to
             * disagree — which is a link error the moment the name
             * carries anything the call cannot see, e.g. its module. */
            cs->ll_call = cg_ll_call(cg, n);
            if (cs->ll_call != NULL &&
                (cs->ll_call->callee != cs->plain_callee ||
                 cg_task_ll_dests(cg, cs->plain_callee) !=
                     cs->ll_call->dests)) {
                cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                        "internal: a call's long-lived destinations do not "
                        "match its callee's");
                cs->ll_call = NULL;
            }
            cx_push(cg, cs->seq,
                    cx_delegate2(cg, cx_emit_user_name_pfx, mod,
                                 cs->plain_callee,
                                 cs->ll_call != NULL ? "velo_lld_"
                                 : n->par_fill       ? "velo_par_"
                                                     : cg->user_prefix,
                                 NULL, 0, NULL));
        } else {
            cx_push(cg, cs->seq, cx_text(cg, cg->user_prefix));
            cx_push(cg, cs->seq, cx_text_n(cg, n->a->text, n->a->text_len));
        }
        /* No generic-dispatch arm: a call site's callee is always a
         * CONCRETE decl (clones carry their instantiation
         * suffix in their NAME). */
    }
}

static void
call_plan_sequencing(cg_t *cg, const velo_ast_node_t *n, call_site_t *cs,
                     const velo_bind_result_t *res, bool did_bind)
{
    /* LEFT-TO-RIGHT ARG SEQUENCING (native call-arg evaluation order).
     * A user-task / method / dispatch call whose arguments — or whose
     * method receiver — have side effects must evaluate them in source
     * order to match the VM; C leaves function call-arg order
     * unspecified. When so, each non-constant argument (and the
     * receiver) is hoisted into a temp assigned via the comma operator
     * in `pre`, in source order, and the call below reads the temps.
     * An `@extern` / `@native` C call sequences too (the VM evaluates
     * its arguments left to right like any call, so excluding it WAS
     * the divergence). Its extra shapes need nothing new: an Out slot
     * writes no argument here (bound[i] == NULL), an Emit pair hoists
     * its two elements into this same `pre` at its own position, and a
     * marshalled argument (str, struct, buffer) is hoisted as its
     * velo-facing value -- the wrapper converts the temp exactly as it
     * converted the expression. A `*args` / `**kwargs` extra is
     * sequenced too, in the vararg/kwargs blocks below: its slot rides
     * an int64 comma temp appended to `pre` after the fixed args — the
     * same source order. That closes what an inline `(int64_t[]){…}`
     * cannot promise: C11 6.7.9p23 leaves an initializer list's element
     * order UNSPECIFIED (not left-to-right), so two side-effecting
     * variadic args would otherwise diverge exactly as a splice-order
     * call once did. The temp DECLARATIONS are emitted by whichever
     * window is currently open (lower_native_stmt for an ordinary
     * statement, lower_native_async_spawn_call for a
     * spawn/sync-call-to-async argument's own nested call) via the
     * shared cg_arg_temp_flush, which is why cg->arg_seq_active gates
     * this: a call lowered with NEITHER window open would otherwise
     * reference an undeclared temp. Keywords written out of parameter
     * order sequence too (velo_ast_bind_eval_order says when it shows):
     * each unit's assignments then join `pre` in the order written. */
    bool seq_args = cg->arg_seq_active;
    int eff_args = (int)n->items.count + (cs->is_method ? 1 : 0);
    bool any_effect = cs->is_method && node_has_call(cs->recv);
    for (size_t si = 0; !any_effect && si < n->items.count; si++) {
        any_effect = node_has_call(n->items.items[si]);
    }
    bool reorder = false;
    if (did_bind) {
        cs->norder = velo_ast_bind_eval_order(res, cs->order, &reorder);
    }
    cs->reorder = seq_args && reorder;
    /* A refused direct call tests the World after its arguments, as the VM
     * does: every argument is hoisted, since one with no call can still
     * fault (`10 // z`, `xs[k]`). */
    cs->needs_seq = seq_args && ((eff_args >= 2 && any_effect) || reorder ||
                                 (cs->extern_refused_direct && eff_args >= 1));
    cs->pre = cs->needs_seq ? cx_seq(cg) : NULL;
}

static void
call_push_context(cg_t *cg, call_site_t *cs)
{
    /* An extern C function takes ONLY the user arguments — none of
     * velo's runtime-prefix parameters. Two exceptions, both about
     * MINTING A STRING: a str-returning extern WRAPPER takes the arena
     * first (to allocate the copied return string), and so does a
     * str-returning `@native` row's C function (see native_ret_str). */
    if (cs->is_extern_nrt || cs->extern_wrap_err) {
        /* The leading fault latch: the noreturn dispatch wrapper's
         * (a dispatch can fail), or a by-address `Array` marshalling
         * wrapper's (a strided view is refused). */
        cx_push(cg, cs->seq, cx_text(cg, "velo__err"));
        cs->first = false;
    }
    if ((!cs->is_extern_call && native_uses_arena(cg)) ||
        cs->extern_wrap_arena || cs->native_ret_str) {
        /* After the latch when both are taken (a by-address `Array`
         * beside a str / struct / list-shaped return or a counted
         * list): the separator was missing and the wrapper call
         * read `velo__errvelo__arena` -- C that does not compile
         * behind an `--emit-c` that exits 0. */
        if (!cs->first) {
            cx_push(cg, cs->seq, cx_text(cg, ", "));
        }
        cx_push(cg, cs->seq, cx_text(cg, "velo__arena"));
        cs->first = false;
    }
    for (int j = 0; cs->ll_call != NULL && j < VELO_LANG_LL_DEST_MAX; j++) {
        /* the `velo_lld_` entry's regions, in parameter order (NULL: the
         * callee's own) */
        if (((cs->ll_call->dests >> j) & 1u) == 0) {
            continue;
        }
        int src = cs->ll_call->src[j];
        cx_push(cg, cs->seq,
                cx_textf(cg, ", %s",
                         src == VELO_LANG_LL_SRC_NONE ? "NULL"
                                                      : cg_ll_arena_name(src)));
    }
    if (!cs->is_extern_call && cg->native_has_files) {
        if (!cs->first) {
            cx_push(cg, cs->seq, cx_text(cg, ", "));
        }
        cx_push(cg, cs->seq, cx_text(cg, "velo__files"));
        cs->first = false;
    }
    if (!cs->is_extern_call && cg->native_has_channels) {
        if (!cs->first) {
            cx_push(cg, cs->seq, cx_text(cg, ", "));
        }
        cx_push(cg, cs->seq, cx_text(cg, "velo__chans"));
        cs->first = false;
    }
    if (!cs->is_extern_call && cg->native_has_sockets) {
        if (!cs->first) {
            cx_push(cg, cs->seq, cx_text(cg, ", "));
        }
        cx_push(cg, cs->seq, cx_text(cg, "velo__sockets"));
        cs->first = false;
    }
    if (!cs->is_extern_call && cg->native_has_fallible) {
        if (!cs->first) {
            cx_push(cg, cs->seq, cx_text(cg, ", "));
        }
        cx_push(cg, cs->seq, cx_text(cg, "velo__err"));
        cs->first = false;
    }
}

/* The receiver as the first user argument, `self`. False when the call failed.
 */
static bool
call_push_receiver(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   call_site_t *cs)
{
    if (!cs->first) {
        cx_push(cg, cs->seq, cx_text(cg, ", "));
    }
    cs->first = false;
    /* The receiver is `self`, evaluated FIRST in the VM (before any
     * argument), so its temp assignment leads `pre`. Hoisted only
     * when it can hold a side effect — a bare place expression is
     * cheap and re-reads nothing. */
    if (cs->needs_seq && node_has_call(cs->recv)) {
        const char *tn = cg_arg_temp_new(cg, ctype_of(cs->recv),
                                         cs->recv->rtype != NULL
                                             ? nominal_decl(cs->recv->rtype)
                                             : expr_struct(cs->recv),
                                         cs->recv->rtype);
        if (tn == NULL) {
            return false;
        }
        cg_arg_temp_emit(cg, cs->pre, cs->seq, tn,
                         lower_native_expr(cg, mod, cs->recv));
        cs->pre_used = true;
    } else {
        cx_push(cg, cs->seq,
                lower_native_expr(cg, mod, cs->recv)); /* the receiver = self */
    }
    return true;
}

static void
call_resolve_sig(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                 call_site_t *cs)
{
    /* Resolve the callee's parameter signature so a struct argument
     * passed to a CT_PROTOCOL parameter can be wrapped into a {tag,
     * obj} value at the call site. A method / protocol-method signature
     * keeps self at items[0], so its real params are offset by one from
     * the call's argument list. */
    if (cs->is_dispatch) {
        cs->sig = method_of(cs->recv->rtype->sdecl, n->a->text, n->a->text_len);
        cs->param_off = 1;
    } else if (cs->is_method) {
        cs->sig = method_of(cs->msdecl, n->a->text, n->a->text_len);
        cs->param_off = 1;
    } else {
        cs->sig = callee_task_decl(cg, mod, n);
        cs->param_off = 0;
    }
}

/* A user-task, method or protocol call binds keyword args + omitted defaults
 * into a positional list (velo_ast_bind_call; a method's past `self`, which
 * was prepended above; a protocol call's against the slot, which declares no
 * default). */
static size_t
call_bind_args(const velo_ast_node_t *n, const call_site_t *cs,
               const velo_ast_node_t **bound, velo_bind_result_t *res,
               bool *did_bind)
{
    size_t nargs;
    if (cs->sig != NULL) {
        char errbuf[128];
        const velo_ast_node_t *at;
        /* The gate proved this bind succeeds; guard the return anyway
         * so res.nfixed is never read after a (would-be) -1 error. */
        int rc =
            velo_ast_bind_call(n, cs->sig, cs->param_off, VELO_AST_BIND_MAX,
                               res, errbuf, sizeof errbuf, &at);
        *did_bind = rc == 0;
        nargs = *did_bind ? (size_t)res->nfixed : 0;
        for (size_t i = 0; i < nargs; i++) {
            bound[i] = res->fixed[i];
        }
    } else {
        nargs = n->items.count < VELO_AST_BIND_MAX ? n->items.count
                                                   : VELO_AST_BIND_MAX;
        for (size_t i = 0; i < nargs; i++) {
            bound[i] = n->items.items[i];
        }
    }
    return nargs;
}

/* An Emit argument, one velo pair fanning out to the C (func, user_data). False
 * when the call failed. */
static bool
call_push_emit_arg(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   call_site_t *cs, const velo_ast_node_t *arg, size_t i,
                   call_xrec_t *xr)
{
    if (arg->kind != VELO_AST_TUPLE || arg->items.count != 2) {
        /* The gate admits only the written pair literal
         * — reaching here otherwise is gate drift, the
         * file's own belt convention. */
        cg_fail(cg, arg, VELO_CG_UNSUPPORTED,
                "an Emit argument reached the emitter as "
                "something other than a pair literal");
        return false;
    }
    /* The Emit pair (GI 7a): ONE velo argument — the gate
     * admitted only a written (chan, value) literal — fans
     * out to the C (func, user_data) pair: the fixed
     * runtime stub, and a run-lifetime arena envelope
     * carrying the lazily-booted host's id. Mirrors the
     * VM's EMIT_FN/EMIT_ENV marshal arms exactly. */
    if (!cs->extern_wrap) {
        /* The DIRECT call is the cast's owner only when
         * no wrapper exists (push_emit_cast's rule): a
         * wrapped callee takes the BARE stub — its typed
         * fn parameter is the match, and the wrapper's
         * call-through casts. */
        push_emit_cast(cg, cs->seq, cs->plain_callee);
    }
    /* SEQUENCED: the pair's two elements
     * must not lower as independent C call arguments to
     * velo_cgrt_emit_env, against the VM's order for THIS
     * argument's own (chan, value) tuple literal (an
     * ordinary 2-tuple, left-to-right like the tuple/list
     * sequencing). Gathered with cg_seq_call_default. */
    const velo_ast_node_t *enodes[2] = {arg->items.items[0],
                                        arg->items.items[1]};
    cx_node_t *evals[2];
    cx_node_t *epre = NULL;
    if (cs->needs_seq) {
        /* The CALL sequences: the pair's two
         * elements join the call's own `pre` at this
         * argument's source position, like any other
         * argument -- a group of their own would run after
         * every hoisted argument, the later ones included. */
        for (size_t k = 0; k < 2; k++) {
            cg_seq_item_t it = cg_seq_plain(cg, mod, enodes[k]);
            if (cg_arg_is_const_literal(enodes[k])) {
                evals[k] = it.value;
                continue;
            }
            const char *tn = cg_arg_temp_new(cg, it.ct, it.sdecl, it.ltype);
            if (tn == NULL) {
                return false;
            }
            cg_arg_temp_emit(cg, call_pre(cg, cs, (int)i), NULL, tn, it.value);
            evals[k] = cx_text(cg, tn);
            cs->pre_used = true;
        }
    } else if (!cg_seq_call_default(cg, mod, arg, enodes, 2, evals, &epre)) {
        return false;
    }
    cx_node_t *einner = cx_seq(cg);
    cx_push(cg, einner,
            cx_text(cg, "velo_cgrt_emit_env("
                        "velo__emit_ensure(), "));
    cx_push(cg, einner, evals[0]);
    cx_push(cg, einner, cx_text(cg, ", "));
    cx_push(cg, einner, evals[1]);
    cx_push(cg, einner, cx_text(cg, ", &velo__emit_envs)"));
    cx_push(cg, cs->seq, cx_text(cg, "velo_chan_host_emit_stub, "));
    cx_push(cg, cs->seq, cg_seq_finish(cg, epre, einner));
    if (xr->on && xr->count + 2 <= VELO_AST_BIND_MAX + 2) {
        xr->param[xr->count] = i + cs->param_off;
        xr->kind[xr->count++] = VELO_EXTERN_EMIT_FN;
        xr->param[xr->count] = i + cs->param_off;
        xr->kind[xr->count++] = VELO_EXTERN_EMIT_ENV;
    }
    return true;
}

/* One bound argument into @p param's slot, hoisted when the call sequences.
 * False when the call failed. */
static bool
call_push_fixed_arg(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    call_site_t *cs, const velo_ast_node_t *arg,
                    const velo_ast_node_t *param, size_t i, call_xrec_t *xr)
{
    cg_ctype_t pct = param != NULL ? param_ctype(cg, param) : CT_OTHER;
    /* An omitted DEFAULT is the callee's expression and resolves in
     * the callee's module — bound_arg_mod carries the rule and the
     * other three readers of the axis. */
    uint16_t amod = bound_arg_mod(param, arg, cs->sig, mod);
    /* Wrap a struct into a {tag, obj} value for a protocol / any /
     * sum parameter (the tag is the struct's declaration index). */
    /* When the call sequences, hoist this argument (unless a bare
     * constant literal, which observes nothing) into a source-order
     * temp typed like the callee's parameter — the same triple the
     * signature declares it from — so its value is materialised
     * before the next argument begins. */
    /* A DIRECT `@extern` call (no wrapper owns the conversion)
     * casts a scalar argument to its row's C type:
     * explicit, so a constant outside the declared width wraps
     * like the VM's pack instead of failing -Werror=overflow.
     * Around the temp when the call sequences. */
    cx_node_t *xcast =
        cs->is_extern_call && !cs->is_native_call && !cs->extern_wrap &&
                !cs->is_extern_nrt && param != NULL && cs->xdp != NULL &&
                i + cs->param_off < cs->xdp->nparams
            ? lower_extern_arg_cast(
                  cg,
                  velo_lang_extern_plan_param(cs->xdp, i + cs->param_off)->kind)
            : NULL;
    if (xcast != NULL) {
        cx_push(cg, cs->seq, xcast);
        cx_push(cg, cs->seq, cx_text(cg, "("));
    }
    if (xr->on && xr->count < VELO_AST_BIND_MAX + 2) {
        xr->param[xr->count] = i + cs->param_off;
        /* What THIS lowering did: a row's cast, or the value
         * as it is (a handle). */
        xr->kind[xr->count++] =
            xcast != NULL && cs->xdp != NULL
                ? (int)velo_lang_extern_plan_param(cs->xdp, i + cs->param_off)
                      ->kind
                : VELO_EXTERN_HANDLE;
    }
    /* An `@extern` parameter's ctype is NOT its argument's C
     * type: param_ctype answers CT_INT for a fixed-width
     * `f32`/`f64` and a counted `List[u8]` (the boundary
     * annotation is not a velo type), so the temp would
     * truncate a float or refuse a list pointer. Its temp is
     * typed from the ARGUMENT, as cg_seq_plain types the Emit
     * pair's -- the value lower_native_expr_to produces for it
     * (a `@native` row's params are ordinary velo types). */
    bool own_ty = cs->is_extern_call && !cs->is_native_call;
    if (cs->needs_seq && !cg_arg_is_const_literal(arg)) {
        const char *tn = cg_arg_temp_new(
            cg, own_ty ? ctype_of(arg) : pct,
            param != NULL && !own_ty ? param_struct(cg, param)
                                     : expr_struct(arg),
            param != NULL && !own_ty ? param->rtype : arg->rtype);
        if (tn == NULL) {
            return false;
        }
        cg_arg_temp_emit(
            cg, call_pre(cg, cs, (int)i), cs->seq, tn,
            lower_native_expr_to_t(cg, amod, arg, pct,
                                   param != NULL ? param->rtype : NULL));
        cs->pre_used = true;
    } else {
        cx_push(cg, cs->seq,
                lower_native_expr_to_t(cg, amod, arg, pct,
                                       param != NULL ? param->rtype : NULL));
    }
    if (xcast != NULL) {
        cx_push(cg, cs->seq, cx_text(cg, ")"));
    }
    return true;
}

/* The bound positional arguments, each a call_push_*_arg. False when the call
 * failed. */
static bool
call_push_fixed_args(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                     call_site_t *cs, const velo_ast_node_t *const *bound,
                     size_t nargs)
{
    /* A DIRECT `@extern` call (no wrapper) lowers its C arguments
     * HERE: announce them to the extern plan's recorder (Debug). */
    call_xrec_t xr;
    xr.count = 0;
    xr.on = cs->is_extern_call && !cs->is_native_call && !cs->extern_wrap &&
            !cs->is_extern_nrt &&
            !velo_lang_meta_is_coroutine_extern(cs->plain_callee);
    for (size_t i = 0; i < nargs; i++) {
        if (bound[i] == NULL) {
            /* An `@extern` OUT slot: the binder wrote no argument here
             * because the call site writes none. The WRAPPER owns the
             * temp and passes `&temp` to the C symbol, so nothing is
             * emitted at the velo-facing call. */
            continue;
        }
        if (!cs->first) {
            cx_push(cg, cs->seq, cx_text(cg, ", "));
        }
        cs->first = false;
        const velo_ast_node_t *arg = bound[i];
        const velo_ast_node_t *param =
            cs->sig != NULL && i + cs->param_off < cs->sig->items.count
                ? cs->sig->items.items[i + cs->param_off]
                : NULL;
        if (cs->xdp != NULL && i + cs->param_off < cs->xdp->nparams &&
            velo_lang_extern_plan_param(cs->xdp, i + cs->param_off)->kind ==
                VELO_EXTERN_EMIT_FN) {
            if (!call_push_emit_arg(cg, mod, n, cs, arg, i, &xr)) {
                return false;
            }
            continue;
        }
        if (!call_push_fixed_arg(cg, mod, n, cs, arg, param, i, &xr)) {
            return false;
        }
    }
    if (xr.on) {
        cg_xrec_begin(cs->plain_callee);
        for (uint32_t k = 0; k < xr.count; k++) {
            cg_xrec_slot(cs->plain_callee, k, xr.kind[k], xr.param[k], NULL,
                         false, 0);
        }
    }
    return true;
}

/* `*args: T` collects the extra positionals into a fresh List[T]
 * (each stored via lower_slot_store per T); `**kwargs: T` collects
 * the extra keywords into a Dict[str,T] (the keyword names are the
 * string keys). Both are passed after the fixed params, and are
 * empty (but present) when the callee declares them and the call
 * supplies no extras. */
static bool
call_push_varargs(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                  call_site_t *cs, const velo_bind_result_t *res)
{
    if (!cs->first) {
        cx_push(cg, cs->seq, cx_text(cg, ", "));
    }
    cs->first = false;
    if (res->nextra_pos == 0) {
        cx_push(cg, cs->seq,
                cx_text(cg, "velo_cglist_i64_new(velo__arena, "
                            "(const int64_t *)0, 0)"));
    } else {
        cg_ctype_t elem_ct = annotation_ctype(cg, res->vararg_param->a);
        cx_push(cg, cs->seq,
                cx_text(cg, "velo_cglist_i64_new(velo__arena, "
                            "(int64_t[]){"));
        for (int e = 0; e < res->nextra_pos; e++) {
            if (e > 0) {
                cx_push(cg, cs->seq, cx_text(cg, ", "));
            }
            /* A `*args` element is a plain array initializer, whose
             * element order C leaves UNSPECIFIED (C11 6.7.9p23) —
             * so when the call sequences, each non-constant extra
             * rides the same source-order comma temp as a fixed
             * arg. Its value is the int64 slot store, so the temp
             * is an int64_t; it appears in `pre` after the fixed
             * args, which is exactly its source position (extras
             * follow the fixed params). */
            if (cs->needs_seq && !cg_arg_is_const_literal(res->extra_pos[e])) {
                const char *tn = cg_arg_temp_new(cg, CT_INT, NULL, NULL);
                if (tn == NULL) {
                    return false;
                }
                cg_arg_temp_emit(
                    cg, call_pre(cg, cs, res->nfixed + e), cs->seq, tn,
                    lower_slot_store(cg, mod, elem_ct, res->extra_pos[e]));
                cs->pre_used = true;
            } else {
                cx_push(cg, cs->seq,
                        lower_slot_store(cg, mod, elem_ct, res->extra_pos[e]));
            }
        }
        cx_push(cg, cs->seq, cx_textf(cg, "}, %d)", res->nextra_pos));
    }
    return true;
}

/* The `**kwargs` Dict[str,T], the last argument. False when the call failed. */
static bool
call_push_kwargs(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                 call_site_t *cs, const velo_bind_result_t *res)
{
    if (!cs->first) {
        cx_push(cg, cs->seq, cx_text(cg, ", "));
    }
    /* The last argument lowered: nothing follows that would need a
     * separator, so `first` is not updated. */
    if (res->nextra_kw == 0) {
        cx_push(cg, cs->seq,
                cx_text(cg, "velo_cgdict_new(velo__arena, (velo_cgstr "
                            "**)0, (const int64_t *)0, 0)"));
    } else {
        cx_push(cg, cs->seq,
                cx_text(cg, "velo_cgdict_new(velo__arena, "
                            "(velo_cgstr *[]){"));
        for (int e = 0; e < res->nextra_kw; e++) {
            if (e > 0) {
                cx_push(cg, cs->seq, cx_text(cg, ", "));
            }
            const velo_ast_node_t *kw = res->extra_kw[e];
            cx_push(cg, cs->seq, cx_text(cg, "velo_cgstr_lit(velo__arena, "));
            cx_push(cg, cs->seq,
                    cx_copy_n(cg, CX_CSTR, kw->text, kw->text_len));
            cx_push(cg, cs->seq, cx_textf(cg, ", %u)", kw->text_len));
        }
        cx_push(cg, cs->seq, cx_text(cg, "}, (int64_t[]){"));
        cg_ctype_t val_ct = annotation_ctype(cg, res->kwargs_param->a);
        for (int e = 0; e < res->nextra_kw; e++) {
            if (e > 0) {
                cx_push(cg, cs->seq, cx_text(cg, ", "));
            }
            /* The `**kwargs` VALUES take the same treatment as the
             * `*args` extras above (the KEYS are compile-time
             * string literals — no side effect, never hoisted). The
             * value array is another unspecified-order initializer,
             * so a non-constant value hoists to a source-order
             * int64 temp. kwargs follow both the fixed args and
             * *args in source order, so appending to `pre` last is
             * correct. */
            const velo_ast_node_t *kwv = res->extra_kw[e]->a;
            if (cs->needs_seq && !cg_arg_is_const_literal(kwv)) {
                const char *tn = cg_arg_temp_new(cg, CT_INT, NULL, NULL);
                if (tn == NULL) {
                    return false;
                }
                cg_arg_temp_emit(
                    cg, call_pre(cg, cs, res->nfixed + res->nextra_pos + e),
                    cs->seq, tn, lower_slot_store(cg, mod, val_ct, kwv));
                cs->pre_used = true;
            } else {
                cx_push(cg, cs->seq, lower_slot_store(cg, mod, val_ct, kwv));
            }
        }
        cx_push(cg, cs->seq, cx_textf(cg, "}, %d)", res->nextra_kw));
    }
    return true;
}

/* A task, method, dispatch or extern call, in the steps above.
 *
 * A method call `recv.m(args)`: a concrete receiver ->
 * velo_user_<Struct>___S___<m>(…, recv, …); a protocol receiver ->
 * velo_dispatch_<Protocol>___S___<m>(…, recv, …) where recv is the
 * {tag, obj} value dispatched on. The receiver becomes self either way.
 */
static cx_node_t *
lower_call_general(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    call_site_t cs = {.seq = cx_seq(cg), .first = true};
    call_site_resolve(cg, mod, n, &cs);
    call_push_callee(cg, mod, n, &cs);
    cx_push(cg, cs.seq, cx_text(cg, "("));
    call_resolve_sig(cg, mod, n, &cs);
    const velo_ast_node_t *bound[VELO_AST_BIND_MAX];
    velo_bind_result_t res;
    bool did_bind = false;
    size_t nargs = call_bind_args(n, &cs, bound, &res, &did_bind);
    call_plan_sequencing(cg, n, &cs, &res, did_bind);
    call_push_context(cg, &cs);
    if (cs.is_method && !call_push_receiver(cg, mod, n, &cs)) {
        return cx_text(cg, "");
    }
    if (!call_push_fixed_args(cg, mod, n, &cs, bound, nargs)) {
        return cx_text(cg, "");
    }
    if (did_bind && res.vararg_param != NULL &&
        !call_push_varargs(cg, mod, n, &cs, &res)) {
        return cx_text(cg, "");
    }
    if (did_bind && res.kwargs_param != NULL &&
        !call_push_kwargs(cg, mod, n, &cs, &res)) {
        return cx_text(cg, "");
    }
    cx_push(cg, cs.seq, cx_text(cg, cs.extern_bool_ret ? ") != 0)" : ")"));
    if (cs.extern_refused_direct) {
        cx_node_t *guarded = cx_seq(cg);
        cx_push(cg, guarded, cx_text(cg, "("));
        cx_push(cg, guarded, extern_world_refused_call(cg, cs.plain_callee));
        cx_push(cg, guarded,
                cx_text(cg, cs.xdp->ret.kind == VELO_EXTERN_VOID
                                ? " ? (void)0 : "
                                : " ? 0 : "));
        cx_push(cg, guarded, cs.seq);
        cx_push(cg, guarded, cx_text(cg, ")"));
        cs.seq = guarded;
    }
    for (int k = 0; cs.reorder && k < cs.norder; k++) {
        if (cs.unit_pre[cs.order[k]] != NULL) {
            cx_push(cg, cs.pre, cs.unit_pre[cs.order[k]]);
        }
    }
    if (cs.pre_used) {
        /* `( t0 = (a0), t1 = (a1), …, callee(…, t0, t1, …) )` — the
         * comma operator sequences the pre-assignments left-to-right,
         * then the call reads the temps. An extern_bool_ret call
         * already carries its own `(… != 0)` parentheses inside
         * `seq`, so the normalisation stays the comma's last
         * operand. */
        cx_node_t *wrap = cx_seq(cg);
        cx_push(cg, wrap, cx_text(cg, "("));
        cx_push(cg, wrap, cs.pre);
        /* `seq` is the CHILD (the built call expression), pushed into
         * the `wrap` sequence; the arguments are not swapped. */
        // NOLINTNEXTLINE(readability-suspicious-call-argument)
        cx_push(cg, wrap, cs.seq);
        cx_push(cg, wrap, cx_text(cg, ")"));
        return lower_call_depth_guarded(cg, n, cg_call_needs_depth_guard(cg, n),
                                        wrap);
    }
    return lower_call_depth_guarded(cg, n, cg_call_needs_depth_guard(cg, n),
                                    cs.seq);
}

/* A tier answers the calls of its topic, or NULL when @p n is not one of them;
 * every arm of a tier returns a node, never NULL. THE ORDER IS THE LOWERING'S:
 * a name-keyed arm can match a call a later tier also matches, and what falls
 * through every tier is a task, method, dispatch or extern call. */
typedef cx_node_t *(*lower_call_tier_fn)(cg_t *cg, uint16_t mod,
                                         const velo_ast_node_t *n);

static const lower_call_tier_fn g_call_tiers[] = {
    lower_call_served,      lower_call_shared,      lower_call_copies,
    lower_call_tensor,      lower_call_value_forms, lower_call_file_reads,
    lower_call_text,        lower_call_dict_reads,  lower_call_file_handles,
    lower_call_sockets,     lower_call_channels,    lower_call_constructors,
    lower_call_collections, lower_call_strings,     lower_call_conversions,
    lower_call_math,
};

cx_node_t *
lower_expr_call(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* A CALL always has a CALLEE — the parser cannot build one without it,
     * and the checker resolved it. Stated ONCE, here, so the lowering below
     * may read `n->a` freely. The alternative is a null guard at each of
     * the dozen places that read it, which reads as though the callee were
     * optional — and only ever half of them get written, which is exactly
     * the state this found the file in. */
    assert(n->a != NULL);
    if (n == cg->offload_finish) {
        /* After its park, an offload row's call reads the task's slot; an
         * open's finish mints its File in the task's pool. */
        if (call_is_open_site(cg, n)) {
            return cx_text(cg, "velo_cgopen_finish_eu(velo__files, "
                               "velo__arena, velo__t->velo__oslot.ctx, "
                               "velo__err)");
        }
        return cx_textf(cg, "%s(velo__arena, velo__t->velo__oslot.ctx)",
                        call_offload_ops(n)->cfinish);
    }
    for (size_t t = 0; t < sizeof g_call_tiers / sizeof g_call_tiers[0]; t++) {
        cx_node_t *r = g_call_tiers[t](cg, mod, n);
        if (r != NULL) {
            return r;
        }
    }
    return lower_call_general(cg, mod, n);
}
