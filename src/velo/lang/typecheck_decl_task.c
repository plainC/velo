/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_decl_task.c
 * @brief Checker: task signatures and task bodies.
 *
 * build_task_sig, the generator shape and definite-return rules, the unique
 * name check, and check_task / check_task_body.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/extern_abi.h" /* the POS bits (extern_scalar_spelled) */
#include "velo/lang/extern_ffi.h" /* fixed-width @extern boundary types */
#include "velo/lang/meta.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_decl_internal.h"
#include "velo/lang/typecheck_effects.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"

/* Build @p decl's signature into the sig table. Factored out of Pass 1 because
 * MONOMORPHIZATION needs one for each clone it synthesizes — a clone is an
 * ordinary task the program did not contain a moment ago, and it must resolve
 * like any other. Returns the new signature's INDEX (stable across the
 * pointer-array's reallocs — as is the tc_sig_t * itself, now that slots are
 * individually allocated), or -1 when the check failed (the caller stops) — the
 * caller keeps the index rather than re-finding the sig by NAME, where a
 * collision would silently hand back the wrong one. */
int
build_task_sig(tc_t *tc, const velo_ast_node_t *decl)
{
    /* before anything (a generic's monomorphization included)
     * reads the parameter list. */
    check_unique_names(tc, decl,
                       (const velo_ast_node_t *const *)decl->items.items,
                       decl->items.count, "parameter");
    if (decl->c != NULL) {
        check_unique_names(tc, decl,
                           (const velo_ast_node_t *const *)decl->c->items.items,
                           decl->c->items.count, "type parameter");
    }
    if (tc->failed) {
        return -1;
    }
    if (tc->nsigs == tc->sigs_cap) {
        int newcap = tc->sigs_cap == 0 ? 16 : tc->sigs_cap * 2;
        /* The realloc moves the POINTER ARRAY only — every tc_sig_t stays where
         * it was allocated, which is the whole point: type_t.sig and the
         * recorded mono tuples keep raw sig pointers across this growth. */
        tc_sig_t **grown = (tc_sig_t **)realloc(
            (void *)tc->sigs, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            return -1;
        }
        tc->sigs = grown;
        tc->sigs_cap = newcap;
    }
    /* Ascends from 0 and is never decremented — so it cannot index before the
     * table. Stated, as the other counters are. */
    assert(tc->nsigs >= 0 && tc->nsigs < tc->sigs_cap);
    tc_sig_t *sig = calloc(1, sizeof(*sig));
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
        return -1;
    }
    int sig_idx = tc->nsigs;
    sig->name = decl->text;
    sig->name_len = decl->text_len;
    sig->decl = decl;
    /* A task's effects are INFERRED only (DEC-FX-7): the stamp the back pass
     * tc_fx_settle made exact; the type a task-as-value carries. */
    ((velo_ast_node_t *)decl)->fx_stamp |= tc_fx_seed_of(tc, decl);
    sig->effects = decl->fx_stamp;
    if (!tc_nameidx_add(&tc->sig_idx, decl->text, decl->text_len)) {
        free(sig);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
        return -1;
    }
    {
        /* The lowest sig row of a decl is the one sig_of_decl answers. */
        int old = tc_ptrmap_get(&tc->sig_by_decl, decl);
        if ((old < 0 || old >= tc->nsigs || tc->sigs[old]->decl != decl) &&
            !tc_ptrmap_put(&tc->sig_by_decl, decl, tc->nsigs)) {
            tc_nameidx_pop(&tc->sig_idx);
            free(sig);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            return -1;
        }
    }
    tc->sigs[tc->nsigs++] = sig;
    validate_type_params(tc, decl, TC_MAX_PARAMS);
    /* Its annotations name types from the module that DECLARED it, so they
     * resolve in that module's scope — a signature mentioning a struct the
     * importer never imported is the module's business, not the importer's. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = decl->mod_id;
    /* A generic task's `[T, …]` are in scope while its parameter/return
     * annotations are resolved, so a `T` becomes a type variable. (A clone has
     * none: its annotations were substituted, so they resolve concretely.) */
    tc->tparam_scope = decl->c;
    /* …and its const-generic VALUE parameters may appear as SYMBOLIC EXTENTS
     * in a shape here — and NOWHERE else. The signature is the
     * whole widened surface: `task matmul[M: int, K: int, N: int](a:
     * Tensor[F32, [M, K]], b: Tensor[F32, [K, N]]) -> Tensor[F32, [M, N]]`.
     * Cleared on every exit below, beside tparam_scope, so a body's annotations
     * resolve under the T1 rule (in a clone the literals are already spliced
     * in). */
    tc->dimvar_scope = decl_has_value_tparams(decl) ? decl->c : NULL;
    /* An extern fn's return may be a fixed-width boundary type (i32/f64/…),
     * which resolves to its velo-facing int/float; every other task resolves
     * its return normally. */
    type_t fw_ret;
    if (decl->b == NULL && extern_fixed_width_type(decl->a, &fw_ret)) {
        sig->ret = fw_ret;
    } else {
        sig->ret = ty_from_annotation(tc, decl->a);
    }
    sig->nparams = (int)decl->items.count;
    for (int p = 0; p < sig->nparams && p < TC_MAX_PARAMS; p++) {
        if (decl->items.items[p]->flag) {
            sig->mut_params |= 1u << p; /* `mut xs` */
        }
    }
    if (sig->nparams > TC_MAX_PARAMS) {
        tc->tparam_scope = NULL;
        tc->dimvar_scope = NULL;
        tc->cur_mod = saved_mod;
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "task '%.*s' has too many "
                "parameters",
                (int)decl->text_len, decl->text);
        return -1;
    }
    /* `Out[T]` parameters, in declaration order — the tail of the return tuple
     * this signature is rewritten to below. Bounded by nparams, which the
     * TC_MAX_PARAMS check above has already accepted, so this cannot overrun.
     */
    const type_t *outs[TC_MAX_PARAMS];
    int nouts = 0;
    for (int p = 0; p < sig->nparams; p++) {
        const velo_ast_node_t *param = decl->items.items[p];
        /* `*args` is a List of its (annotated) element type; `**kwargs` is a
         * Dict from str to its (annotated) value type; a bare annotation types
         * any element/value. */
        if (param->aux == VELO_AST_PARAM_VARARG) {
            /* Like a normal parameter, a variadic must name its ELEMENT type —
             * an unannotated `*args` collects into an untyped List (the TY_ANY
             * residue the static language does not allow). Require `*args: T`
             * (-> List[T]). */
            if (param->a == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                        "the variadic '*%.*s' needs an element type annotation "
                        "(write '*%.*s: <type>'); an untyped variadic is not "
                        "allowed",
                        (int)param->text_len, param->text, (int)param->text_len,
                        param->text);
            }
            type_t et =
                param->a ? ty_from_annotation(tc, param->a) : scalar(TY_ANY);
            /* `*args: T` IS a `List[T]`, so it is a list-element position and
             * takes the list element's fence. Found by probe, not by argument:
             * without this an Array packed into a variadic reached a SPAWN
             * (the spawn fence reads the callee's declared params, which for a
             * variadic is the LIST, not the element) and the child got a
             * borrowed pointer into the parent's pool. */
            if (array_fence(tc, et, param, "a variadic '*args' element")) {
                et = scalar(TY_ANY);
            }
            if (et.kind == TY_ERRUNION) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                        "a variadic '*args' element cannot be fallible (%s) "
                        "yet",
                        tn(et));
                et = scalar(TY_ANY);
            }
            const type_t *elem = param->a ? elem_ptr(tc, et) : NULL;
            sig->params[p] = list_of(elem);
        } else if (param->aux == VELO_AST_PARAM_KWARGS) {
            /* Likewise `**kwargs` must name its VALUE type — `**kwargs: T`
             * (-> Dict[str, T]); an unannotated one is an untyped Dict value.
             */
            if (param->a == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                        "the variadic '**%.*s' needs a value type annotation "
                        "(write '**%.*s: <type>'); an untyped variadic is not "
                        "allowed",
                        (int)param->text_len, param->text, (int)param->text_len,
                        param->text);
            }
            type_t vt =
                param->a ? ty_from_annotation(tc, param->a) : scalar(TY_ANY);
            /* `**kwargs: T` IS a `Dict[str, T]` — the dict-value fence, for
             * the same reason as the variadic list above. */
            if (array_fence(tc, vt, param, "a variadic '**kwargs' value")) {
                vt = scalar(TY_ANY);
            }
            if (vt.kind == TY_ERRUNION) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                        "a variadic '**kwargs' value cannot be fallible (%s) "
                        "yet",
                        tn(vt));
                vt = scalar(TY_ANY);
            }
            const type_t *val = param->a ? elem_ptr(tc, vt) : NULL;
            sig->params[p] = dict_of(elem_ptr(tc, scalar(TY_STRING)), val);
        } else if (param->a == NULL) {
            /* Every task parameter must name its type: an unannotated parameter
             * would be `any` (dynamically typed), which the static language no
             * longer allows. A value that is one of several struct types uses a
             * sum type (`type X = A | B`). */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                    "parameter '%.*s' needs a type annotation",
                    (int)param->text_len, param->text);
            sig->params[p] = scalar(TY_ANY);
        } else {
            /* An extern fn's parameter may be a fixed-width boundary type
             * (i32/f64/…) → its velo-facing int/float; else resolve normally.
             */
            type_t fw;
            const velo_ast_node_t *outi = NULL;
            const velo_ast_node_t *emiti = NULL;
            if (decl->b == NULL && has_extern_attr(decl) &&
                velo_lang_extern_emit_type(param->a, &emiti)) {
                /* `Emit[T]` (GI 7a): ONE declared parameter standing for
                 * the C (func, user_data) pair; the call site supplies ONE
                 * argument — a (Chan[T], T) pair — so the binder needs no
                 * Emit awareness (the pair-argument derivation, amended
                 * from the two-argument draft: the binder is decl-indexed
                 * and a one-slot-two-args shape would thread a second
                 * channel through all five bind sites). T = int in 7a. */
                if (emiti == NULL || emiti->text_len != 3 ||
                    memcmp(emiti->text, "int", 3) != 0) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                            "'Emit[T]' takes exactly 'int' for now (the "
                            "discriminant sent per event): Emit[int]");
                    sig->params[p] = scalar(TY_ANY);
                } else {
                    type_t it = scalar(TY_INT);
                    type_t ct = chan_of(elem_ptr(tc, it));
                    const type_t *pair[2];
                    pair[0] = elem_ptr(tc, ct);
                    pair[1] = elem_ptr(tc, it);
                    sig->params[p] = tuple_of_n(tc, pair, 2);
                }
            } else if (decl->b == NULL && has_extern_attr(decl) &&
                       velo_lang_extern_out_type(param->a, &outi)) {
                /* `Out[T]`: the C callee writes THROUGH this parameter. The
                 * velo-facing type of the slot is T (that is what comes back),
                 * and the slot itself leaves the call site — see the return
                 * rewrite below. Only on the extern path, so `Out` anywhere
                 * else stays the unknown type ty_from_annotation reports. */
                if (outi == NULL) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                            "'Out' takes a single type ('Out[T]')");
                    sig->params[p] = scalar(TY_ANY);
                } else {
                    type_t ot;
                    if (extern_fixed_width_type(outi, &ot)) {
                        sig->params[p] = ot;
                    } else {
                        sig->params[p] = ty_from_annotation(tc, outi);
                    }
                    /* T is NARROWER than the boundary types generally: the
                     * callee writes it into a fixed-size scratch slot whose
                     * address velo hands over, so only a scalar or an OPAQUE
                     * handle qualifies. The rest fail badly rather than oddly —
                     *   Out[str]              velo reads a raw `char *` as a
                     *                         velo string (out-of-bounds read);
                     *   Out[native struct]    the callee writes sizeof(T) into
                     *                         an 8-byte slot (measured: an
                     *                         ASan stack smash);
                     *   Out[None]             there is no value to come back.
                     * Refused HERE so both backends may assume the narrow set,
                     * which is exactly what each implements. */
                    if (param->b != NULL) {
                        /* A default is dead on an out: nothing at the call
                         * site can supply the slot, so the value would never
                         * be read. Silently ignored before this. */
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                                "an 'Out[T]' parameter cannot have a default: "
                                "the callee supplies its value");
                    }
                    type_t ot_r = sig->params[p];
                    bool out_ok =
                        ((ot_r.kind == TY_INT || ot_r.kind == TY_FLOAT ||
                          ot_r.kind == TY_BOOL) &&
                         extern_scalar_spelled(outi, ot_r, VELO_EXTERN_POS_OUT,
                                               true)) ||
                        (ot_r.kind == TY_STRUCT && ot_r.sdecl != NULL &&
                         ot_r.sdecl->flag);
                    /* A refinement / alias of a scalar has the kind but
                     * spells no row at all: its own wording,
                     * apart from a row the OUT position does not
                     * admit (bool) or a non-scalar T. */
                    bool refined =
                        !out_ok &&
                        (ot_r.kind == TY_INT || ot_r.kind == TY_FLOAT) &&
                        !extern_scalar_spelled(outi, ot_r, VELO_EXTERN_POS_ALL,
                                               true);
                    if (refined) {
                        tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                                "'Out[T]' parameter '%.*s': a refinement or "
                                "alias of int / float names no C width; "
                                "declare the base type",
                                (int)param->text_len, param->text);
                        sig->params[p] = scalar(TY_ANY);
                    } else if (!out_ok) {
                        tc_fail(
                            tc, VELO_ERROR_LANG_TYPE, param,
                            "'Out[T]' takes a scalar (int / float, or a "
                            "fixed-width i8..i64 / u8..u64 / c_long / c_ulong "
                            "/ f32 / f64) or "
                            "an opaque '@extern' handle: the callee writes "
                            "T into a slot velo sizes for it");
                        sig->params[p] = scalar(TY_ANY);
                    } else {
                        outs[nouts++] = elem_ptr(tc, sig->params[p]);
                    }
                }
            } else if (decl->b == NULL && has_extern_attr(decl) &&
                       velo_lang_extern_u8_array_type(param->a)) {
                /* `List[u8]` (T-CAP c, array_len=): a counted byte array.
                 * `u8` is `@extern`-only and unresolvable via
                 * ty_from_annotation (exactly like a bare fixed-width
                 * param), so this must run BEFORE the generic fallback —
                 * the fixed-width branch below cannot see it either,
                 * since it only inspects the TOP-LEVEL annotation name
                 * ("List", not "u8"). The velo-facing element type is a
                 * plain `int` (the width lives only at the boundary, same
                 * as a bare fixed-width scalar param). Whether array_len=
                 * actually accompanies it, and whether it is the
                 * signature's ONE such parameter, needs the whole
                 * signature and is validated in check_extern_task. */
                sig->params[p] = list_of(elem_ptr(tc, scalar(TY_INT)));
            } else if (decl->b == NULL &&
                       extern_fixed_width_type(param->a, &fw)) {
                sig->params[p] = fw;
            } else {
                sig->params[p] = ty_from_annotation(tc, param->a);
            }
        }
    }
    /* An `@extern` with out parameters returns them ALONGSIDE its C result: the
     * declaration mirrors the C prototype (that is what `@extern` is for) and
     * the velo-facing shape is derived from it, so a caller writes
     * `rc, db = _open(path, flags, None)`.
     *
     * A `None` C return contributes NOTHING to the tuple — TY_NONE is not a
     * value a caller could bind — so a void callee with one out parameter
     * returns that out BARE rather than a 1-tuple, which is also what makes
     * `Tuple[T]` (a real 1-tuple) still spellable and distinct. */
    if (nouts > 0 && !tc->failed) {
        sig->extern_c_ret = sig->ret;
        sig->extern_has_outs = true;
        const type_t *elems[TC_MAX_PARAMS + 1];
        uint32_t n = 0;
        if (sig->ret.kind != TY_NONE) {
            elems[n++] = elem_ptr(tc, sig->ret);
        }
        for (int o = 0; o < nouts; o++) {
            elems[n++] = outs[o];
        }
        sig->ret = n == 1 ? *elems[0] : tuple_of_n(tc, elems, n);
        /* Record the DERIVED return on the DECL node, which is the only
         * channel both backends can read it through. It cannot go on the
         * ANNOTATION node (`decl->a`): that still says what C returns —
         * `-> i32` — and must keep saying so, both for the boundary check and
         * because an annotation whose recorded type contradicts its own text
         * is the round-trip hazard the expansion passes warn about. So the
         * annotation keeps the C type and the decl carries the velo-facing
         * one; `extern_velo_ret_type` in codegen_types_ctype.c is the reader.
         */
        record_node_type(tc, decl, sig->ret);
    }
    tc->tparam_scope = NULL;
    tc->dimvar_scope = NULL;
    tc->cur_mod = saved_mod;
    return tc->failed ? -1 : sig_idx;
}

/* Reject every SUSPENDING construct inside a generator body: an instance is
 * a consumer-driven sub-machine with no scheduler presence, so nothing could
 * ever resume a parked one — sleep, spawn/await, select, `with Domain()`,
 * coop loops, and the parking calls (recv / accept / sock_recv) are all
 * compile errors. (Under the old eager desugar a park in a generator ran as
 * the CALLER's park on the VM; nothing in the corpus or examples used it.
 * Threading a `sleep` through the pull is a documented follow-up.) The
 * parking CALLS are rejected by NAME — a user task shadowing `recv` etc.
 * would be over-rejected here; renaming is the escape hatch, noted so the
 * message is not mistaken for a resolver bug. The set here is SYNTACTIC;
 * its TRANSITIVE half — a generator calling a helper task / method that
 * itself sleeps, recvs or awaits, and the waits this list does not name
 * (`for` over a channel, a bounded `send`, a timed socket write, a TLS park)
 * — is tc_check_generator_waits (typecheck_defer.c), which runs
 * after every body is checked so it can read each callee's recorded body.
 * Before it, such a program checked, faulted at run time on the VM and
 * ABORTED the C emitter. A file `with` desugars to a BLOCK in the
 * parser and never reaches the WITH arm, so it stays legal by construction.
 * (No argument-borrow rule (mutation through /
 * escape of a by-ref parameter) applies: generator instances
 * ALIAS the consumer's pools: both backends share arguments
 * identically, so there is no divergence to
 * make unrepresentable.)
 *
 * @p what names the CALLER's kind of body in the diagnostics ("a generator
 * body" / "an enum method body") — a second caller reuses the
 * identical suspend-free rule for an enum method: self is a bare int64
 * ordinal with no owning task/region/scheduler infrastructure, so nothing
 * could resume a park there either. Scoping this deliberately NARROWER than a
 * struct method (which may freely spawn/await/open a Domain) is this slice's
 * call, not the design's — admitting async/generator enum methods is
 * follow-up work, not a rule this language needs. */
typedef struct {
    tc_t *tc;
    const char *what;
} gen_body_reject_parks_q_t;

static velo_ast_visit_t
gen_body_reject_parks_visit(const velo_ast_node_t *n, void *ctx)
{
    tc_t *tc = ((gen_body_reject_parks_q_t *)ctx)->tc;
    const char *what = ((gen_body_reject_parks_q_t *)ctx)->what;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    switch (n->kind) {
    case VELO_AST_SLEEP:
    case VELO_AST_SPAWN:
    case VELO_AST_AWAIT:
    case VELO_AST_SELECT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                "%s cannot suspend — it is driven by its "
                "consumer, one yield per pull",
                what);
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_WITH:
        /* VELO_AST_WITH is ONLY ever the `with Domain()` form — the file
         * `with` desugars to a BLOCK (LET + block-defer close) in the parser
         * and never reaches this kind, so a file `with` in a generator stays
         * legal by construction. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, n, "%s cannot open a Domain", what);
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_CANCEL:
        /* Follows from the WITH arm above: with no Domain openable here, there
         * is none to cancel. Named explicitly so the message says that rather
         * than the generic one. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                "%s cannot cancel a Domain (it cannot open one)", what);
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_FOR:
    case VELO_AST_WHILE:
        if (n->flag) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                    "a coop loop cannot appear in %s (there is no scheduler "
                    "slice to yield to)",
                    what);
            return VELO_AST_VISIT_SKIP;
        }
        break;
    case VELO_AST_CALL:
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            !velo_ast_callee_is_pinned_builtin(n->a) &&
            sig_lookup(tc, n->a->text, n->a->text_len) != NULL) {
            /* A USER task of a builtin's name shadows it (the resolution
             * rule check_call applies): this is an ordinary call, whose waits
             * the transitive generator rule (tc_check_generator_waits)
             * judges -- not the builtin's message by its spelling. */
            break;
        }
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            name_eq(n->a, "reply")) {
            /* Not a park, but the owed reply belongs to the TASK that took
             * the call, and a generator body acts for no task (the VM runs
             * its frame above a floor that owes no call) —
             * This is the syntactic half; a helper's reply()
             * is refused by tc_check_generator_waits, and the
             * VM's run-time CHAN_REPLY fault stays as the belt. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                    "%s cannot reply() — answer the call in the task that "
                    "recv()'d it",
                    what);
            return VELO_AST_VISIT_SKIP;
        }
        if (n->a != NULL && n->a->kind == VELO_AST_IDENT &&
            (name_eq(n->a, "recv") || name_eq(n->a, "ask") ||
             name_eq(n->a, "accept") || name_eq(n->a, "connect") ||
             name_eq(n->a, "sock_recv") || name_eq(n->a, "sock_read") ||
             name_eq(n->a, "sock_read_bytes"))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, n, "%s cannot block on %.*s()",
                    what, (int)n->a->text_len, n->a->text);
            return VELO_AST_VISIT_SKIP;
        }
        break;
    default:
        break;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
gen_body_reject_parks(tc_t *tc, const velo_ast_node_t *n, const char *what)
{
    gen_body_reject_parks_q_t q = {tc, what};
    (void)velo_ast_visit(n, gen_body_reject_parks_visit, &q);
}

/* The `List[T]` node a generator's yielded element hangs off, unwrapping a
 * fallible generator's error union first.
 *
 * ONE COPY, read by BOTH check_task and check_method, because this is exactly
 * the shape CLAUDE.md says must become a named predicate: the second reader is
 * how the bug got in. Since `-> yields T ! E` parses (parser.c), a generator's
 * annotation is `List[T]` OR a VELO_AST_ERRUNION_TYPE wrapping it whose items
 * are the ERROR VARIANTS -- so a reader that digs out items[0] without
 * unwrapping gets the first error struct. Two DISTINCT failures came of the
 * missing second copy, both measured: with ONE variant the checker rejected
 * legal code ("yielding int from a generator declared `-> yields Bad`"); with
 * TWO OR MORE the count test failed, gen_elem stayed TY_ANY, and the yield
 * type check was DISABLED ENTIRELY -- a silent static-typing hole.
 *
 * Returns NULL when @p decl has no annotation. */
const velo_ast_node_t *
gen_elem_annotation(const velo_ast_node_t *decl)
{
    const velo_ast_node_t *ann = decl != NULL ? decl->a : NULL;
    if (ann != NULL && ann->kind == VELO_AST_ERRUNION_TYPE) {
        ann = ann->a;
    }
    return ann;
}

/* The two shape rules the parser enforces on a generator declaration (a
 * generator needs a body, and `-> yields T` is rewritten to `List[T]`),
 * re-checked here because a macro can build a declaration the parser never saw:
 * an item macro's `TaskDecl(..., is_generator=True)` is reified straight into
 * a task/method node. One copy, read by check_task and
 * check_method. Returns false (after reporting) when the shape is wrong. */
bool
check_generator_shape(tc_t *tc, const velo_ast_node_t *decl)
{
    if (!decl->is_generator) {
        return true;
    }
    if (decl->b == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED, decl,
                "a generator needs a body");
        return false;
    }
    const velo_ast_node_t *ann = gen_elem_annotation(decl);
    if (ann == NULL || ann->kind != VELO_AST_TYPE || ann->text_len != 4 ||
        memcmp(ann->text, "List", 4) != 0 || ann->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_UNEXPECTED, decl,
                "a generator needs `-> yields T`");
        return false;
    }
    return true;
}

static bool block_terminates(bool fault_ok, const velo_ast_node_t *blk);

/* True if the `match` @p m ends every path through it: some arm ALWAYS runs,
 * AND every arm's body terminates.
 *
 * "ALWAYS RUNS" IS AN UNGUARDED WILDCARD (`_`) OR BARE CAPTURE — OR, since the
 * L4 enum-totality slice, `m->flag` (set by check_stmt's VELO_AST_MATCH arm,
 * via enum_match_is_total): the arms' plain member patterns cover every
 * member of a non-`@flags` enum subject. Nothing else. `match` is
 * Python-style with NO exhaustiveness requirement (docs/lang/README.md): an
 * unmatched subject simply falls through. A guard can be false at runtime,
 * and every other pattern kind can fail to match.
 *
 * A COMPLETE SUM DISPATCH IS NOT TOTAL, and that is a MEASURED refusal, not
 * caution. A `type Shape = Circle | Rect` subject looks closed, and a first cut
 * of this rule admitted `case Circle(r): … / case Rect(w, h): …` for exactly
 * that reason. But a struct / sum / protocol slot is a NULLABLE POINTER — see
 * `assignable`, which spells that out — so `s = None` type-checks into a
 * `Shape`, matches no variant arm, and falls straight through. Measured with
 * the arm in place: a `-> str` task with a complete two-variant dispatch and a
 * None subject still SEGFAULTED ON BOTH BACKENDS (rc=139), which is the very
 * defect this rule exists to make unwritable. Restoring the idiom is a change
 * to sum NULLABILITY, not to this walk.
 *
 * AN ENUM SLOT HAS NO SUCH HOLE, which is exactly why it gets the exception
 * the sum case is refused: kind_assignable falls through to `from == to` for
 * TY_ENUM (assignable has no `from.kind == TY_NONE && to.kind == TY_ENUM`
 * admission the way it does for TY_STRUCT/TY_SUM/TY_PROTOCOL), so None is
 * REFUSED at an enum-typed slot — there is no null subject a complete
 * member dispatch could fail to match. `@flags` is carved back out: a
 * combination value (`RED | GREEN`) matches no single member, so an
 * all-members match over a `@flags` enum still falls through and still needs
 * the wildcard — enum_match_is_total's caller checks `!enum_is_flags`.
 *
 * A fallible subject's checker-enforced error coverage is likewise NOT a source
 * of totality: it says every ERROR variant has an arm and nothing at all about
 * the OK half, which still falls through without a catch-all.
 *
 * The guard is read off `arm->b`, which the refinement splice MUTATES — but
 * only for a PAT_REFINE arm, and a refinement pattern is neither a wildcard nor
 * a capture, so the arms this asks about have a guard that is stable across a
 * second check of the same AST (the trap pattern_has_refine documents).
 *
 * ONE COUPLING TO KNOW ABOUT: a bare capture matches unconditionally at the
 * LANGUAGE level, but the C backend lowers `case v:` over a `T ! E` subject to
 * `if (!…is_err)` — an arm that can be skipped. That is safe only because the
 * fallible-match coverage rule (check_stmt's VELO_AST_MATCH arm) already forces
 * an unconditional arm for every error variant, so the skipped path is covered
 * by one of those. Relaxing that rule would make this capture arm unsound. */
static bool
match_terminates(bool fault_ok, const velo_ast_node_t *m)
{
    /* Every arm's body terminates AND some arm is guaranteed to run
     * (match_is_total: the one shared
     * totality predicate match_diverts also builds on) — an untaken
     * fall-through is itself a live, non-terminating path. */
    for (size_t i = 0; i < m->items.count; i++) {
        const velo_ast_node_t *arm = m->items.items[i];
        if (arm == NULL || arm->kind != VELO_AST_MATCH_CASE) {
            return false;
        }
        if (!block_terminates(fault_ok, arm->c)) {
            return false;
        }
    }
    return match_is_total(m);
}

/* Does a `break` leave the loop @p loop: an unlabeled one not inside a nested
 * loop, or one naming @p loop's label from any depth? A lambda's body is its
 * own function. */
typedef struct {
    const velo_ast_node_t *loop;
    bool nested;
} loop_left_q_t;

static velo_ast_visit_t
loop_left_visit(const velo_ast_node_t *n, void *ctx)
{
    const loop_left_q_t *q = ctx;
    switch (n->kind) {
    case VELO_AST_LAMBDA:
        return VELO_AST_VISIT_SKIP;
    case VELO_AST_BREAK:
        if (n->text == NULL) {
            return q->nested ? VELO_AST_VISIT_SKIP : VELO_AST_VISIT_STOP;
        }
        return q->loop->label != NULL && n->text_len == q->loop->label_len &&
                       memcmp(n->text, q->loop->label, n->text_len) == 0
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    case VELO_AST_FOR:
    case VELO_AST_WHILE:
        if (!q->nested) {
            /* Below here only a labeled break can reach the loop. */
            loop_left_q_t inner = {q->loop, true};
            return q->loop->label != NULL &&
                           velo_ast_visit(n, loop_left_visit, &inner)
                       ? VELO_AST_VISIT_STOP
                       : VELO_AST_VISIT_SKIP;
        }
        return VELO_AST_VISIT_DESCEND;
    default:
        return VELO_AST_VISIT_DESCEND;
    }
}

static bool
loop_is_left(const velo_ast_node_t *loop)
{
    loop_left_q_t q = {loop, false};
    return velo_ast_visit(loop->b, loop_left_visit, &q);
}

/* True if the statement @p n is a call spelled `fault(...)`. */
static bool
stmt_is_fault_call(const velo_ast_node_t *n)
{
    const velo_ast_node_t *call = n->a;
    return call != NULL && call->kind == VELO_AST_CALL && call->a != NULL &&
           call->a->kind == VELO_AST_IDENT && call->a->text_len == 5 &&
           memcmp(call->a->text, "fault", 5) == 0;
}

static bool
is_fault_name(const velo_ast_node_t *n)
{
    return n->text != NULL && n->text_len == 5 &&
           memcmp(n->text, "fault", 5) == 0;
}

/* A node that BINDS the name `fault` (a parameter, a local, a loop variable):
 * any named node but a plain use of the identifier. */
static velo_ast_visit_t
fault_binder_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->kind != VELO_AST_IDENT && is_fault_name(n)) {
        *(bool *)ctx = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does a top-level item bind `fault`? Asked up to twice per task, so it scans
 * only the items appended since the last ask: the decision stays linear in
 * the program. Items are only appended at the end or filtered in order
 * (drop_generics); a filter below the mark moves item fault_seen - 1 or
 * shrinks the count, and either rescans from the start. An in-place
 * replacement or rename of a scanned item would go stale. */
static bool
fault_bound_at_top(tc_t *tc)
{
    const velo_ast_list_t *items = &tc->program->items;
    if (tc->fault_seen > items->count ||
        (tc->fault_seen > 0 &&
         items->items[tc->fault_seen - 1] != tc->fault_last)) {
        tc->fault_seen = 0;
        tc->fault_top_bound = false;
    }
    for (size_t i = tc->fault_seen; i < items->count; i++) {
        tc->fault_top_bound =
            tc->fault_top_bound || is_fault_name(items->items[i]);
    }
    tc->fault_seen = items->count;
    tc->fault_last = items->count > 0 ? items->items[items->count - 1] : NULL;
    return tc->fault_top_bound;
}

bool
tc_fault_is_builtin_in(tc_t *tc, const velo_ast_node_t *decl)
{
    /* Decided on the source alone, so the answer is the same before and
     * after the call kinds are stamped and in every pass: nothing at the top
     * level, and nothing in @p decl, may bind the name `fault`. */
    if (fault_bound_at_top(tc)) {
        return false;
    }
    bool bound = false;
    (void)velo_ast_visit(decl, fault_binder_visit, &bound);
    return !bound;
}

/* True if @p n definitely transfers control out of the enclosing task/method —
 * the ONE definition read by the definite-return rule (see
 * check_definite_return). Conservative by construction: an unlisted statement
 * kind falls through, so a shape this does not model is only ever
 * OVER-rejected (a diagnosable compile error), never under-rejected (the
 * silent backend divergence the rule exists to make unwritable).
 *
 * A `for` is never a terminator (it may iterate zero times), nor a `while`
 * that may exit on its condition. `while True:` that no `break` leaves
 * (loop_is_left) cannot fall through: the self-tail-call rewrite wraps a
 * task's body in such a loop when the body as written terminates
 * (typecheck_tailcall.c). A statement `fault(msg)` never returns
 * (@p fault_ok: the name means the builtin, tc_fault_is_builtin_in). `try`/
 * `except`/`raise` need no arm at all: they were removed from the language
 * (parser.c), errors are values. */
static bool
stmt_terminates(bool fault_ok, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    switch (n->kind) {
    case VELO_AST_RETURN:
    case VELO_AST_FAIL:
        return true;
    case VELO_AST_EXPR_STMT:
        return fault_ok && stmt_is_fault_call(n);
    case VELO_AST_BLOCK:
        return block_terminates(fault_ok, n);
    case VELO_AST_WITH:
    case VELO_AST_TRANSACTION:
        /* A transaction's body runs to its commit at least once.
         * `with Domain([dur]) as d:` — the body runs UNCONDITIONALLY (there is
         * no zero-iteration path), so a `return`/`fail` inside it ends the
         * task: the escape join runs and control leaves. Fourteen VM/eval
         * cases write exactly this shape (test_vm_domain_return_exits_block
         * and its siblings). A FILE `with` never reaches here — the parser
         * desugars it to a BLOCK — so it is covered by the arm above. */
        return block_terminates(fault_ok, n->b);
    case VELO_AST_IF:
        /* c = the else branch: another IF for `elif`, a BLOCK for `else`, NULL
         * when the chain has no `else` — and a chain without one has a path
         * that runs no arm at all. */
        return n->c != NULL && block_terminates(fault_ok, n->b) &&
               stmt_terminates(fault_ok, n->c);
    case VELO_AST_MATCH:
        return match_terminates(fault_ok, n);
    case VELO_AST_WHILE:
        return n->a != NULL && n->a->kind == VELO_AST_BOOL && n->a->flag &&
               !loop_is_left(n);
    default:
        return false;
    }
}

/* True if the BLOCK @p blk definitely transfers control out. Any terminating
 * statement does it — the statements after one are unreachable. */
static bool
block_terminates(bool fault_ok, const velo_ast_node_t *blk)
{
    if (blk == NULL || blk->kind != VELO_AST_BLOCK) {
        return false;
    }
    for (size_t i = 0; i < blk->items.count; i++) {
        if (stmt_terminates(fault_ok, blk->items.items[i])) {
            return true;
        }
    }
    return false;
}

void
tc_set_fault_rule(tc_t *tc, const velo_ast_node_t *decl)
{
    tc->fault_rule = tc_fault_is_builtin_in(tc, decl) ? VELO_AST_FAULT_BY_NAME
                                                      : VELO_AST_FAULT_STAMPED;
}

bool
tc_block_terminates(tc_t *tc, const velo_ast_node_t *decl,
                    const velo_ast_node_t *blk)
{
    return block_terminates(tc_fault_is_builtin_in(tc, decl), blk);
}

/* an unannotated task / method whose returns join to one type
 * (`return set()` beside `return s`, s a Set[int]) settles that type only after
 * every return was checked, so each returned VALUE is restamped with it here
 * (adopt_join_type -- the one copy of "an empty literal takes the join's
 * type"). Walks the body's statements for RETURN nodes; a lambda's own returns
 * belong to the lambda. */
typedef struct {
    tc_t *tc;
    type_t ret;
} adopt_return_types_q_t;

static velo_ast_visit_t
adopt_return_types_visit(const velo_ast_node_t *n, void *ctx)
{
    tc_t *tc = ((adopt_return_types_q_t *)ctx)->tc;
    type_t ret = ((adopt_return_types_q_t *)ctx)->ret;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_RETURN) {
        adopt_join_type(tc, n->a, ret);
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
adopt_return_types(tc_t *tc, const velo_ast_node_t *n, type_t ret)
{
    adopt_return_types_q_t q = {tc, ret};
    (void)velo_ast_visit(n, adopt_return_types_visit, &q);
}

/* An unannotated return whose inferred type has a container with no element
 * type -- `return set()`, and also `return {}`,
 * `return []`, `return (set(), 1)` -- names nothing downstream can supply: the
 * caller's `Set[K]` does not reach back into the callee's MAKE_SET, so a
 * struct add would fault at run time. Same rule as `mut s = set()` / `s = {}`:
 * name the type. Gated like the ANY-return check (the recording pass only).
 * unnamed_container_kind finds the container, however deep it sits. */
void
reject_unnamed_container_return(tc_t *tc, const velo_ast_node_t *decl,
                                type_t ret, const char *what)
{
    if (tc->types == NULL || decl->a != NULL || !tc->ret_seen || tc->failed) {
        return;
    }
    ty_kind_t k = unnamed_container_kind(ret);
    if (k == TY_ANY) {
        return;
    }
    uint32_t nlen = 0;
    const char *nm = decl_name(decl, &nlen);
    const char *word = k == TY_SET    ? "set"
                       : k == TY_DICT ? "dict"
                       : k == TY_CHAN ? "channel"
                                      : "list";
    if (k == ret.kind) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "cannot infer the element type of the %s %s '%.*s' returns "
                "- annotate its return type (e.g. `-> %s`)",
                word, what, (int)nlen, nm,
                k == TY_SET    ? "Set[int]"
                : k == TY_DICT ? "Dict[str, int]"
                : k == TY_CHAN ? "Chan[int]"
                               : "List[int]");
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
            "cannot infer the element type of %s %s in the value the %s "
            "'%.*s' returns - annotate its return type",
            k == TY_CHAN ? "a" : "an empty", word, what, (int)nlen, nm);
}

/* THE DEFINITE-RETURN RULE. A task or method whose return type is not None
 * must return (or `fail`) on every path; a body that can reach its end is a
 * compile error here, in the ONE checker both backends run, so both reject it
 * identically.
 *
 * IT CLOSES A SILENT DIVERGENCE, the project's costliest defect class. A
 * `-> int` task whose `match` has no fall-through return answered -1 natively
 * and 0 on the VM (tools/parity.sh: DIVERGE), and its `-> str` twin
 * SEGFAULTED on both backends — the emitted C carries gcc's own
 * "control reaches end of non-void function". Since refinement signatures
 * (`-> Pos`) are writable, a fall-off could also mint a
 * refinement-violating value with no diagnostic at all.
 *
 * EXCLUDED, each for its own reason: a None return (there is no value to
 * produce) and a `None ! E` one (falling off is the ok half, None, on both
 * backends: the VM's implicit None and the emitter's zeroed result, whose
 * error flag is clear); a GENERATOR (`-> yields T`, whose returns are bare and
 * whose fall-off IS normal exhaustion); an un-inferrable TY_ANY return (already
 * its own error, reported by the caller); and a body-less `@extern`/`@native`
 * task, which never reaches here.
 *
 * NO PASS GUARD IS NEEDED, and that is a property of the walk rather than an
 * oversight: it is purely SYNTACTIC — it reads statement kinds and the name
 * `fault`, never a recorded type — so its verdict on one body is identical in
 * every fixpoint round and in Pass 2. There is nothing for a `tc->types` or
 * round counter to gate. `tc_fail`'s own `quiet` guard already keeps the
 * inference pre-pass silent, so the diagnostic is raised exactly once, by
 * Pass 2.
 *
 * @p decl is the TASK_DECL or method node (for the position and name), @p what
 * the word for it, @p body its block, and @p ret its effective return type —
 * the annotation's, or the fixpoint's inference when there is none. */
void
check_definite_return(tc_t *tc, const velo_ast_node_t *decl, const char *what,
                      const velo_ast_node_t *body, type_t ret)
{
    if (tc->failed || body == NULL || ret.kind == TY_NONE ||
        ret.kind == TY_ANY ||
        (ret.kind == TY_ERRUNION && ret.elem != NULL &&
         ret.elem->kind == TY_NONE)) {
        return;
    }
    if (block_terminates(tc_fault_is_builtin_in(tc, decl), body)) {
        return;
    }
    /* THE SOURCE NAME: a monomorphized clone must report itself as `pick[int]`,
     * never as `pick___G___int` — an internal name in an error message is an
     * error message about the wrong program (decl_name). */
    uint32_t nlen = 0;
    const char *nm = decl_name(decl, &nlen);
    tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
            "%s '%.*s' can reach the end of its body without returning a "
            "value; its %s return type is %s, so every path must end in a "
            "'return' (or 'fail' or 'fault(...)')",
            what, (int)nlen, nm, decl->a != NULL ? "declared" : "inferred",
            tn(ret));
}

static void check_task_body(tc_t *tc, const velo_ast_node_t *task,
                            const tc_sig_t *sig);

/* every name in @p items (parameters, or a `[T, ...]` list) must
 * be unique. A duplicate was accepted and then aborted the Debug VM's kind
 * walk / failed to compile natively. Names both positions (1-based). This is
 * also the `*args`/`**kwargs`-vs-positional and `self`-twice rule: they are
 * the same list. @p what is "parameter" or "type parameter". */
void
check_unique_names(tc_t *tc, const velo_ast_node_t *owner,
                   const velo_ast_node_t *const *items, size_t n,
                   const char *what)
{
    for (size_t i = 1; i < n && !tc->failed; i++) {
        for (size_t j = 0; j < i; j++) {
            if (items[i]->text_len == items[j]->text_len &&
                memcmp(items[i]->text, items[j]->text, items[i]->text_len) ==
                    0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE,
                        items[i]->line != 0 ? items[i] : owner,
                        "duplicate %s '%.*s' (positions %zu and %zu)", what,
                        (int)items[i]->text_len, items[i]->text, j + 1, i + 1);
                return;
            }
        }
    }
}

/* Check parameter @p p's default against its declared type @p pt, as its
 * first check (a call that omits it re-checks it,
 * check_task_sig_call_bind_arg). No local is in scope: a default evaluates
 * at each call, in the callee's declaration scope (tc_default_scope_enter).
 * Shared by a task's and a method's parameter list. */
void
tc_check_param_default(tc_t *tc, const velo_ast_node_t *p, type_t pt)
{
    if (macro_syntax_default_param(tc, p)) {
        /* A MACRO-SYNTAX default is the tokens a macro invocation that
         * omits this argument behaves as if it had written — reflected,
         * never evaluated. So it is not a value expression and is not
         * checked as one, exactly as a supplied bracket argument is never
         * resolved (`@grad[const=[w, b]]` names nothing). */
        return;
    }
    bool saved_in_default = tc->in_default;
    tc->in_default = true;
    int saved_floor = tc_default_scope_enter(tc);
    /* The declared type is the default's EXPECTED type, exactly as a call
     * argument's parameter type is (check_task_sig_call, which re-checks an
     * omitted default the same way): a lambda default infers its parameters
     * from it. */
    type_t dt = check_expr_expected(tc, p->b, pt);
    tc_default_scope_leave(tc, saved_floor);
    tc->in_default = saved_in_default;
    if (!tc->failed && !assignable(dt, pt)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                "default for parameter '%.*s' is %s, not %s", (int)p->text_len,
                p->text, tn(dt), tn(pt));
    } else {
        mark_widen(p->b, dt, pt);
        type_empty_list_default(tc, p->b, pt);
    }
}

/* Check a task body, with tc->in_mono_clone saying whether it is a
 * monomorphized clone's (re-checks included: a backend's re-check meets the
 * clone as an ordinary program item, with cur_mono unset). */
void
check_task(tc_t *tc, const velo_ast_node_t *task, const tc_sig_t *sig)
{
    bool saved = tc->in_mono_clone;
    int saved_passes = tc->loop_passes; /* a body's own */
    const velo_ast_node_t *saved_body = tc->cur_body;
    tc->in_mono_clone = task->mono_clone;
    tc->loop_passes = 0;
    tc->cur_body = task;
    tc_reach_t saved_reach = tc_borrow_enter(tc); /* DEC-802-4 (b) */
    check_task_body(tc, task, sig);
    tc_borrow_leave(tc, task, saved_reach);
    tc->in_mono_clone = saved;
    tc->loop_passes = saved_passes;
    tc->cur_body = saved_body;
}

static void
check_task_body(tc_t *tc, const velo_ast_node_t *task, const tc_sig_t *sig)
{
    /* This body's names resolve in the module that WROTE it — every module's
     * bodies are checked here, not just the entry one, so a module keeps
     * reaching its own helpers whether or not the importer imported them. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = task->mod_id;
    if (!check_generator_shape(tc, task)) {
        tc->cur_mod = saved_mod;
        return;
    }

    /* `@priority[BAND]`: the meta layer owns the whole rule (no type
     * environment is involved), so this call is the only thing that makes it
     * fire. ABOVE the body-less branch below, not after it — an `@extern` task
     * returns from there, and a band on one would escape validation
     * entirely (`@priority[NONSENSE]` on an `@extern`
     * would compile and run clean).
     *
     * In the REAL pass only: the quiet pre-pass reports nothing, and a band is
     * not a fact inference needs. */
    if (!tc->quiet) {
        int band = VELO_LANG_META_PRIORITY_NONE;
        velo_lang_eval_diag_t pd = {0};
        if (velo_lang_meta_priority(task, &band, &pd) != VELO_SUCCESS) {
            tc_fail(tc, pd.error, task, "%s", pd.msg);
            tc->cur_mod = saved_mod;
            return;
        }
        if (band != VELO_LANG_META_PRIORITY_NONE && task->b == NULL) {
            /* A band is applied to a header this runtime creates. A foreign
             * function has none — it is a C call — and a coroutine `@extern`
             * is minted by velo_module_spawn_v, which never sees one either.
             * Refusing beats accepting-and-ignoring: the attribute would read
             * as doing something. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@priority' cannot apply to the body-less task '%.*s': "
                    "its implementation is C, so it has no velo task header "
                    "to schedule",
                    (int)task->text_len, task->text);
            tc->cur_mod = saved_mod;
            return;
        }
    }
    if (!tc->quiet) {
        tc_check_positive_decl(tc, task);
        if (tc->failed) {
            tc->cur_mod = saved_mod;
            return;
        }
    }
    /* `@facts[...]`: the values are the meta layer's; whether each fact
     * holds is velo_lang_facts_check's, run by a C-backend compile. A
     * body-less task has no body for a fact to be about. */
    if (!tc->quiet) {
        velo_lang_facts_contract_t fc;
        velo_lang_eval_diag_t fd = {0};
        if (velo_lang_meta_facts(task, &fc, &fd) != VELO_SUCCESS) {
            tc_fail(tc, fd.error, fc.at != NULL ? fc.at : task, "%s", fd.msg);
            tc->cur_mod = saved_mod;
            return;
        }
        if (fc.at != NULL && task->b == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, fc.at,
                    "'@facts' cannot apply to the body-less task '%.*s': its "
                    "implementation is C",
                    (int)task->text_len, task->text);
            tc->cur_mod = saved_mod;
            return;
        }
    }
    /* `@export` (EMB1): the exported signature has to be a C signature. ABOVE
     * the body-less branch below for the same reason `@priority` is — that
     * branch RETURNS for an `@extern`/`@native` task, and `@export` has
     * something to say about exactly those (it refuses them). Real pass only:
     * the quiet pre-pass reports nothing. */
    if (!tc->quiet) {
        check_export_task(tc, task);
        if (tc->failed) {
            tc->cur_mod = saved_mod;
            return;
        }
    }
    /* A body-less task is an `@extern` foreign function: there is no velo body
     * to walk (that would deref a NULL task->b). Validate its declaration and
     * stop. Only in the real pass — the quiet inference pre-pass reports
     * nothing and an extern fn has no return to infer.
     *
     * an `@extern` task WITH a body is not tolerated as an
     * INERT decorator — checked and run as an ordinary task, `@extern`
     * ignored. That is now a compile error, for the same reason `@native`
     * below is one: EVERY place that treats a declaration as extern
     * (build_extern_table / build_coro_table, emit_extern_wrappers, the
     * Emit[T]/Out[T]/List[u8] parameter typing above) keys on
     * `task->b == NULL`, so a bodied one was silently compiled as an
     * ordinary task and the C symbol it names was never referenced —
     * accepting-and-ignoring, not "not yet executable". Checked here (not
     * left to `velo_lang_meta_check`'s surface validation, which fires
     * later) so the diagnostic names the mistake at the declaration rather
     * than reporting whatever the body's own type errors happen to be. */
    if (has_extern_attr(task) && task->b != NULL) {
        if (!tc->quiet) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@extern' task '%.*s' must have no body: its "
                    "implementation is the C symbol it names, so a velo "
                    "body would never run",
                    (int)task->text_len, task->text);
        }
        tc->cur_mod = saved_mod;
        return;
    }
    /* A `@native` task MUST be body-less, and this is an error for the same
     * reasons. Measured, both from a type-checked program: the binding wins
     * over the body, so `return 999` never runs and the VM answers 8
     * instead — a body that is silently DEAD; and the C backend's
     * direct-call arm keys on `b == NULL`, so a bodied one gets velo's
     * runtime-prefix arguments prepended and emits
     * `velo_bit_popcount64(velo__arena, 255)`, which does not compile. */
    if (velo_lang_meta_is_native(task) && task->b != NULL) {
        if (!tc->quiet) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@native' task '%.*s' must have no body: its "
                    "implementation is the builtin it names",
                    (int)task->text_len, task->text);
        }
        tc->cur_mod = saved_mod;
        return;
    }
    if (task->b == NULL) {
        /* Stamp the declared return type like a bodied task's:
         * the compiler copies it into the body-less shell's chunk (no
         * executed reader yet -- calls lower to CALL_NATIVE / EXTERN_CALL --
         * but the table does not read ret_kind ANY for a typed decl). For
         * an `@extern` with `Out[T]` parameters sig->ret is the velo-facing
         * result (the rewritten tuple), not the C return. */
        record_node_type(tc, task, sig->ret);
        /* ...and a `@native` row's parameters, as a bodied task's are: the C
         * backend types a call argument's sequencing temp from its parameter
         * (param_ctype), and an unrecorded one is declared int64_t, which
         * truncates a float argument. An `@extern` parameter's boundary type
         * is not a velo type; its temp is typed from the argument. */
        if (velo_lang_meta_is_native(task)) {
            for (int i = 0; i < sig->nparams; i++) {
                record_node_type(tc, task->items.items[i], sig->params[i]);
            }
        }
        if (!tc->quiet) {
            /* TWO kinds of body-less task, and sending a `@native` one through
             * the `@extern` validator is not a near miss: that validator
             * demands `@extern` keys, so it raises a STICKY error which stops
             * the whole check — every later task in the same module then loses
             * its recorded types and the VM reports an unrelated "no typed
             * opcode" from the first arithmetic it meets. Measured, not
             * imagined: that is exactly what a first cut of this did. */
            if (velo_lang_meta_is_native(task)) {
                check_native_task(tc, task, sig);
            } else {
                check_extern_task(tc, task, sig);
            }
        }
        tc->cur_mod = saved_mod;
        return;
    }
    /* Every task should document itself: the parser lifts a leading string
     * literal into task->doc, and it becomes the task's description (and its
     * velo_task_info_t provenance tags). Undocumented is a lint, not an error —
     * the program still compiles and runs, and the backends already treat a
     * missing docstring as an empty description. A module docstring, by
     * contrast, stays mandatory: it is what a task's provenance falls back to.
     */
    if (task->doc == NULL) {
        tc_note(tc, VELO_ERROR_LANG_TYPE, task,
                "task '%.*s' has no docstring (a string literal as its first "
                "statement)",
                (int)task->text_len, task->text);
    }
    /* The entry `main` (module 0, the one nobody can import) must return a
     * by-value escapable result — int / float / bool / char / an enum / None,
     * optionally wrapped in `! E` (a fallible main's OK half alone
     * is held to this rule; see main_return_cannot_escape). A by-reference
     * return (string / container / struct / protocol / sum / …) is a pointer
     * into the top-level task's freed arena and cannot escape, so it is a
     * compile-time error. */
    bool module_task = velo_lang_meta_is_module_task(task);
    if (((task->mod_id == 0 && task->text_len == 4 &&
          memcmp(task->text, "main", 4) == 0) ||
         module_task) &&
        main_return_cannot_escape(sig->ret)) {
        /* Name the OK half in the message, not the whole `T ! E` — the error
         * half is exempt from this rule (see main_return_cannot_escape's own
         * doc) and naming it here would blame the wrong type. */
        type_t offender = sig->ret.kind == TY_ERRUNION && sig->ret.elem != NULL
                              ? *sig->ret.elem
                              : sig->ret;
        /* WITHIN VELO_LANG_EVAL_ERROR_MAX (160) for a realistic offending
         * type name — measured, not assumed (CLAUDE.md's own reminder: a
         * message that ran long once silently dropped its second half). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "the entry task '%.*s' may only return int, float, bool, a "
                "char, an enum, or None, bare or as '! E'; a '%s' result "
                "cannot escape the top-level task",
                (int)task->text_len, task->text, tn(offender));
    }
    tc->nsyms = 0; /* fresh scope per task */
    tc->n_conc_dead = 0;
    tc->conc_dead_all = false;
    tc->cur_ret = sig->ret;
    tc->ret_seen = false; /* fresh return-type accumulator per task */
    tc_set_fault_rule(tc, task);
    tc->ret_unresolved = false;
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = task->c;
    tc->in_generator = task->is_generator;
    tc->cur_generator = task->is_generator ? task : NULL;
    tc->gen_elem = scalar(TY_ANY);
    const velo_ast_node_t *gen_ann = gen_elem_annotation(task);
    if (task->is_generator && gen_ann != NULL && gen_ann->items.count == 1) {
        /* The rewritten annotation is List[T]; the element is its single
         * type argument. Resolved under the task's tparam scope, so a
         * generic generator's `yields T` binds. */
        tc->gen_elem = ty_from_annotation(tc, gen_ann->items.items[0]);
    }
    /* Parameter layout + defaults. `*args` then `**kwargs` (each at most once)
     * must be the trailing params; an ordinary parameter can't follow them. A
     * default must be assignable to its parameter type, and a required
     * parameter can't follow an optional one. Defaults are checked with NO
     * parameters in scope (they evaluate at the call site and can't reference
     * other params). */
    bool seen_default = false;
    bool seen_vararg = false;
    bool seen_kwargs = false;
    for (int i = 0; i < sig->nparams && !tc->failed; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p->aux == VELO_AST_PARAM_VARARG ||
            p->aux == VELO_AST_PARAM_KWARGS) {
            const char *what =
                p->aux == VELO_AST_PARAM_VARARG ? "*args" : "**kwargs";
            if (p->b != NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                        "%s parameter '%.*s' cannot have a default", what,
                        (int)p->text_len, p->text);
            } else if (seen_kwargs ||
                       (p->aux == VELO_AST_PARAM_VARARG && seen_vararg)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                        "%s parameter '%.*s' is misplaced", what,
                        (int)p->text_len, p->text);
            }
            seen_vararg = seen_vararg || p->aux == VELO_AST_PARAM_VARARG;
            seen_kwargs = seen_kwargs || p->aux == VELO_AST_PARAM_KWARGS;
            continue;
        }
        if (seen_vararg || seen_kwargs) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "parameter '%.*s' cannot follow *args/**kwargs",
                    (int)p->text_len, p->text);
        } else if (p->b != NULL) {
            seen_default = true;
            tc_check_param_default(tc, p, sig->params[i]);
        } else if (seen_default && p->op != VELO_TOK_STAR) {
            /* A keyword-only param (after a bare `*`) is exempt: it is always
             * passed by name, so a required one may follow an optional param.
             */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "required parameter '%.*s' cannot follow an optional one",
                    (int)p->text_len, p->text);
        }
    }
    for (int i = 0; i < sig->nparams; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        sym_define(tc, p->text, p->text_len, sig->params[i], true, p->flag);
        sym_set_owns_handle(tc, p->text, p->text_len, true);
        tc_bind_param_frozen(tc, p, sig->params[i], p->flag);
        /* Persist the param's resolved type on its node (the C backend reads it
         * instead of re-matching the annotation text). */
        record_node_type(tc, p, sig->params[i]);
    }
    /* A generic task's `[T, …]` are in scope in its body (so a local `x: T`
     * annotation resolves to the type variable). The pass is provisional only
     * while an unannotated task's return is still unknown (a recursive
     * self-call resolves to TY_ANY and must not trip the ANY gate); once the
     * return has settled the body holds every recording-pass rule, else a
     * stamp the ANY gates never saw reaches a backend. A monomorphized clone
     * has no fixpoint, so it is never provisional. */
    tc->infer_pass =
        (task->a == NULL && !task->mono_clone && sig->ret.kind == TY_ANY);
    const velo_ast_node_t *saved_gen = tc->cur_generic_task;
    tc->cur_generic_task = velo_ast_decl_is_generic(task) ? task : NULL;
    check_block(tc, task->b);
    if (task->is_generator) {
        /* AFTER the body check, so the walk sees the FOLDED body — a park in
         * a dead `@if` arm was spliced away and must not reject (the meta
         * layer's dead-arm invariant); the live arm is in the block now. */
        gen_body_reject_parks(tc, task->b, "a generator body");
    }
    tc->cur_generic_task = saved_gen;
    tc->infer_pass = false;
    /* Persist the task's return type onto its decl node (unread by the
     * interpreters) so the C backend can emit a native return type. An
     * unannotated task's type is inferred from its returns — the checker
     * otherwise leaves it as TY_ANY. A void/no-value body is None; a quiet-pass
     * body whose every return was unresolved stays TY_ANY (retry next fixpoint
     * iteration), distinct from a genuinely returnless void task. */
    type_t ret = task->a != NULL      ? sig->ret
                 : tc->ret_seen       ? tc->ret_acc
                 : tc->ret_unresolved ? scalar(TY_ANY)
                                      : scalar(TY_NONE);
    record_node_type(tc, task, ret);
    if (!task->is_generator) {
        check_definite_return(tc, task, "task", task->b, ret);
    }
    /* An unannotated task whose returns do not resolve to one static type
     * leaves `ret` as TY_ANY — either because the returns disagree (one branch
     * returns an int, another a struct) or because a single return references a
     * value whose type is not known here (a call to a task defined later).
     * Under static typing that is an error, not a silently boxed value:
     * annotate the return type (or, for disagreeing branches, unify them under
     * a sum type). This also catches a genuinely-ANY return, which the
     * provisional-pass check_expr gate above deliberately let through. */
    if (tc->types != NULL && task->a == NULL && tc->ret_seen &&
        ret.kind == TY_ANY && !tc->failed) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, task,
            "cannot infer a single static return type for task '%.*s' — "
            "annotate "
            "its return type; its returns either disagree (unify them under a "
            "sum type) or reference a value whose type is not known here, such "
            "as a task defined later",
            (int)task->text_len, task->text);
    }
    reject_unnamed_container_return(tc, task, ret, "task");
    if (task->a == NULL && tc->ret_seen && ret.kind != TY_ANY &&
        !task->is_generator) {
        adopt_return_types(tc, task->b, ret);
    }
    /* Propagate the inferred return type into the task's signature so a CALL to
     * this (unannotated) task resolves to a concrete type instead of TY_ANY.
     * The return-inference fixpoint (Pass 1.5) drives this: it re-checks every
     * unannotated task each round, and this WIDENS sig->ret monotonically (the
     * join of the new inference with the prior one). That makes inference
     * order-independent — a forward-reference return resolved in an earlier
     * round is picked up, and a partial early commit (which is what breaks a
     * mutual-recursion cycle) is later widened to the join of all branches
     * (e.g. an `int` base joined with a forward return of `float` widens the
     * task to `float`). A concrete-vs-concrete disagreement infers TY_ANY,
     * which is NOT propagated (ret.kind guard): the task keeps its partial
     * concrete type and Pass 2's `return`/assignable check reports the
     * conflict. Any change re-arms the fixpoint; it converges because join only
     * ascends a finite type lattice. In Pass 2 the fixpoint has settled, so the
     * join yields no change (inert). */
    if (task->a == NULL && !tc->failed && ret.kind != TY_ANY) {
        type_t widened =
            sig->ret.kind == TY_ANY ? ret : type_join(tc, sig->ret, ret);
        /* inst_type_same too: a type argument gained (G -> G[int]) is a
         * change type_same cannot see. */
        if (!type_same(&widened, &sig->ret) ||
            !inst_type_same(&widened, &sig->ret)) {
            ((tc_sig_t *)sig)->ret = widened;
            tc->sig_changed = true;
        }
    }
    tc->tparam_scope = saved;
    tc->cur_mod = saved_mod;
}

/* True if @p t names, at any depth, a MONOMORPHIZED struct whose own type
 * arguments still carry a type variable — `Box[T]` (Box with methods) behind
 * a field of a struct that is NOT itself cloned. Such a field can never be
 * rewritten to a clone (there is no concrete tuple), yet the generic original
 * leaves the program: reject the shape rather than dangle. */
bool
type_opens_mono_struct(const type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == TY_STRUCT && t->sdecl != NULL &&
        struct_is_monomorphized(t->sdecl) &&
        (type_has_var(t->elem) || type_has_var(t->key))) {
        return true;
    }
    return type_opens_mono_struct(t->elem) || type_opens_mono_struct(t->key);
}
