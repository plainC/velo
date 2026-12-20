/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_call_method.c
 * @brief Method calls: struct, str and container receivers.
 *
 * The struct METHOD calls (bound and dispatched), the str method table, the
 * `.copy()` / `.deepcopy()` receivers and check_call_method, which routes a
 * method call to the tensor, str, container or struct arm. See typecheck.c's
 * own top-of-file doc for the two-pass checker this file is a satellite of.
 */

#include <stdbool.h>
#include <string.h>

#include "velo/lang/crossing.h" /* VELO_LANG_CROSS_DEEPCOPY */
#include "velo/lang/meta.h"     /* VELO_LANG_META_NOCOPY */
#include "velo/lang/native.h"
#include "velo/lang/set_bulk.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h" /* macro_charge_default_check */
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"

/* Does call @p node write a keyword argument? */
static bool
call_has_kwarg(const velo_ast_node_t *node)
{
    for (size_t i = 0; i < node->items.count; i++) {
        if (node->items.items[i]->kind == VELO_AST_KWARG) {
            return true;
        }
    }
    return false;
}

/* Does method @p m declare a default for any parameter? */
static bool
method_has_default(const velo_ast_node_t *m)
{
    for (size_t i = 1; i < m->items.count; i++) {
        if (m->items.items[i]->b != NULL) {
            return true;
        }
    }
    return false;
}

/* Bind method call @p node's arguments to @p m's parameters past `self`
 * (velo_ast_bind_call, the task call's binder), into a scratch result the
 * caller pops (tc_bindres_pop). NULL, the call failed, on an arity or keyword
 * error. Through a protocol @p m is the slot, which declares no default
 * (DEC-2072-1 (a)), so every argument is passed, by position or keyword. */
static velo_bind_result_t *
check_call_struct_method_args(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *callee,
                              const velo_ast_node_t *m)
{
    if (!call_has_kwarg(node) && !method_has_default(m) &&
        node->items.count + 1 != m->items.count) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "method '%.*s' expects %zu argument(s), got %zu%s",
                (int)callee->text_len, callee->text, m->items.count - 1,
                node->items.count,
                node->items.count + 1 > m->items.count &&
                        tc_logging_percent_args(tc, node, m)
                    ? "; format the message with an f-string, f\"x={x}\""
                    : "");
        return NULL;
    }
    if (m->items.count > (size_t)VELO_AST_BIND_MAX + 1) {
        return NULL; /* the method's own check refuses its parameter count */
    }
    velo_bind_result_t *res = tc_bindres_push(tc);
    if (res == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return NULL;
    }
    char errbuf[128];
    const velo_ast_node_t *at = node;
    if (velo_ast_bind_call(node, m, 1, VELO_AST_BIND_MAX, res, errbuf,
                           sizeof errbuf, &at) < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s", errbuf);
        tc_bindres_pop(tc);
        return NULL;
    }
    return res;
}

/* Method call `obj.m(args)` — the callee is an ATTR (split out of
 * check_call so this ~400-line arm carries its own stack frame instead of
 * inflating the dispatcher's). Handles the tensor-view/kernel receiver, the
 * built-in str/char/list/set/dict method rewrites, and the general
 * struct/enum/protocol method dispatch. Every path returns. */
/* The general struct/enum/protocol method dispatch (split out
 * of check_call_method for the same reason — this half alone carries the
 * tvar_binding_t[TC_MAX_PARAMS] binding table). `recv` is the already-typed
 * receiver. */
/* The tvar-binding + argument-check half of a struct/enum/protocol method
 * call (split out of check_call_struct_method so the
 * tvar_binding_t[TC_MAX_PARAMS] table and the per-argument temporaries do
 * not inflate the dispatcher's own frame). `m` is the already-resolved
 * method decl. Sets `*reached_end` when control fell through to where the
 * caller's resolver-annotation step runs (every other path already failed
 * or returned early with `tc->tparam_scope` restored). */
static type_t
check_call_struct_method_bind(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *callee, type_t recv,
                              const velo_ast_node_t *m, bool *reached_end)
{
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = recv.sdecl->c;
    tvar_binding_t *mb = tc_bindings_push(tc);
    if (mb == NULL) {
        tc->tparam_scope = saved;
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    int mnb = struct_instance_bindings(&recv, mb);
    /* A generic struct's method called on a receiver whose type argument is
     * a foreign type var — e.g. `b.holds(x)` inside `use[U](b: Box[U])`,
     * where the method's T binds to U — cannot be specialized (the receiver
     * is not a concrete instantiation): the VM leaves the method a single
     * tag-dispatched chunk and codegen fail-to-emits it. Reject it,
     * mirroring the cross-generic TASK-call rule. A method on the struct's
     * OWN type var (a `self`-method call within the struct, Box[T]) is the
     * identity (bound.sdecl == var) and stays fine — the specialization
     * carries the concrete T. */
    for (int i = 0; i < mnb && !tc->failed; i++) {
        if (mb[i].bound.kind == TY_VAR && mb[i].bound.sdecl != mb[i].var) {
            tc->tparam_scope = saved;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "method '%.*s' is called on a generic-typed receiver, "
                    "so its instantiation cannot be determined; a generic "
                    "that calls a method on another generic must use a "
                    "concrete instance, not its own type parameters",
                    (int)callee->text_len, callee->text);
            tc_bindings_pop(tc);
            return scalar(TY_ANY);
        }
    }
    /* The method's own signature resolves in the module that WROTE the
     * method — the same split the tparam_scope juggling below makes: the
     * ARGUMENT is the caller's, the PARAMETER is the method's. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = m->mod_id;
    type_t mret = subst(tc, method_ret_type(tc, m), mb, mnb);
    tc->cur_mod = saved_mod;
    /* THE TARGETED GENERIC-METHOD DIAGNOSTIC (queue F2): an unannotated
     * method on a GENERIC struct — the original as a receiver, or a
     * clone's own method mid-monomorphization — is outside the
     * inference fixpoint (clones are checked once, after Pass 1.5), so
     * its call would fall through to the vague catch-all "expression
     * has no static type". Name the actual rule and the fix instead.
     * Quiet fixpoint rounds are suppressed by tc_fail's quiet no-op;
     * a NON-generic method's TY_ANY is transient there and its settled
     * failure reports at the METHOD (check_method's twin error). */
    /* Keyed on the RECEIVER being generic — the original (tparams) or a
     * monomorphized clone (the dedicated mono_clone flag; src_name is a
     * DISPLAY field and stays rendering-only), NOT on cur_mono: inside
     * a clone's body a call to a NON-generic struct's un-inferrable
     * method must keep its own (method-level) diagnostic, not this one.
     * Gated exactly as the fully-static ANY gate it pre-empts
     * (recording + non-provisional): an infer_pass body's discarded
     * call to such a method is ACCEPTED, as at HEAD, and the loose
     * checker keeps its documented any-(unchecked) posture — the
     * review measured both narrowing without this guard. The early
     * return skips the quiet-mode argument walk the list/dict branches
     * above keep; benign here (widening comes from bodies, never call
     * sites) and tc_fail no-ops in quiet anyway. Note the original
     * renders its bare name ('Box') outside a clone, while inside any
     * monomorphized clone a concrete instance renders the instantiation
     * ('Box[int]') — deliberate, each is the spelling the programmer wrote
     * at that site. */
    bool recv_generic =
        velo_ast_decl_is_generic(recv.sdecl) || recv.sdecl->mono_clone;
    if (tc->types != NULL && !tc->infer_pass && mret.kind == TY_ANY &&
        m->a == NULL && !m->is_generator && !method_has_dunder_contract(m) &&
        recv_generic) {
        tc->tparam_scope = saved;
        uint32_t snl = 0;
        /* decl_name, not ->text: a CLONE's text is the mangled symbol
         * (Box___G___int) — "an internal name in an error message is an
         * error message about the wrong program". Inside any
         * monomorphized clone (struct or task), a concrete generic instance
         * (`self`, a local) renders its arguments (`Box[int]`), as the
         * clone's own name does. */
        const char *sn = decl_name(recv.sdecl, &snl);
        if (tc->in_mono_clone && recv.elem != NULL && !type_has_var(&recv)) {
            sn = tn(recv);
            snl = (uint32_t)strlen(sn);
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "method '%.*s' of generic struct '%.*s' has no return "
                "annotation — a generic struct's methods are checked per "
                "instantiation, outside the return-inference fixpoint, so "
                "their return types are not inferred; annotate it (e.g. "
                "`def %.*s(self) -> ...:`)",
                (int)callee->text_len, callee->text, (int)snl, sn,
                (int)callee->text_len, callee->text);
        tc_bindings_pop(tc);
        return scalar(TY_ANY);
    }
    /* m->items = [self, p1, …]; the call supplies p1… (self is implicit),
     * bound as a task call's are (keywords, omitted defaults). */
    velo_bind_result_t *res =
        check_call_struct_method_args(tc, node, callee, m);
    if (res == NULL) {
        tc->tparam_scope = saved;
        tc_bindings_pop(tc);
        return mret;
    }
    /* DEC-802-4 (b): what the result may borrow; `self` is slot 0. */
    tc_callrec_open(tc, node, tc_method_borrow_key(tc, recv, m), false, mret, m,
                    recv_generic, recv.sdecl);
    tc_callrec_arg(tc, node, callee->a, 0, false, mret, recv);
    for (int i = 0; i < res->nfixed && !tc->failed; i++) {
        const velo_ast_node_t *mp = m->items.items[i + 1];
        const velo_ast_node_t *a = res->fixed[i];
        /* An omitted argument binds the method's DEFAULT: the method's
         * expression, checked in its module as check_task_sig_call_bind_arg
         * checks a task's, and a fresh value per call (no alias, no
         * borrow, no `mut` refusal). */
        bool dflt = a == mp->b;
        tc->tparam_scope = recv.sdecl->c; /* the parameter is the method's */
        tc->cur_mod = m->mod_id;          /* …and so is its module */
        type_t pt = subst(tc, ty_from_annotation(tc, mp->a), mb, mnb);
        tc->cur_mod = saved_mod;
        /* The argument is in the caller's scope, and is checked AGAINST the
         * parameter type, as a task call's and a constructor's
         * are: `b.run(lambda n: n + 1)` infers the lambda's parameter from
         * the method's `(int) -> int`. */
        bool saved_in_default = tc->in_default;
        int saved_floor = tc->sym_floor;
        /* Not shared_generic_default: a generic struct's clone owns its own
         * copy of each default, so one is never checked for two
         * instantiations as a generic task's shared default is. */
        if (dflt) {
            if (!macro_charge_default_check(tc, node, a)) {
                break;
            }
            tc->cur_mod = m->mod_id;
            tc->in_default = true;
            saved_floor = tc_default_scope_enter(tc);
        } else {
            tc->tparam_scope = saved;
        }
        type_t arg = check_expr_expected(tc, a, pt);
        tc_default_scope_leave(tc, saved_floor);
        tc->cur_mod = saved_mod;
        tc->in_default = saved_in_default;
        tc->tparam_scope = saved;
        if (!assignable(arg, pt)) {
            char hint[256];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "argument %d of '%.*s' expects %s, got %s%s", i + 1,
                    (int)callee->text_len, callee->text, tn(pt), tn(arg),
                    protocol_receiver_hint(arg, pt, hint, sizeof hint));
        } else {
            mark_widen(a, arg, pt);
        }
        if (dflt) {
            continue;
        }
        /* Door D3: a `mut` parameter of a method (or of a
         * protocol slot: the slot's spelling is the contract) may mutate
         * its argument, so a frozen one is refused. */
        if (!tc->failed && mp->flag) {
            tc_check_mut_arg(tc, a, pt, mp->text, mp->text_len, callee->text,
                             callee->text_len, (size_t)i + 1);
        }
        tc_call_alias_add(tc, a, pt, mp->flag);
        tc_callrec_arg(tc, node, a, i + 1, false, mret, pt);
    }
    tc_bindres_pop(tc);
    tc->tparam_scope = saved;
    tc_bindings_pop(tc);
    *reached_end = true;
    return mret;
}

/* `o.f(x)` on a FUNCTION-TYPED FIELD `f` (DEC-567-7 (a)): the ATTR resolves
 * FIELD-BEFORE-METHOD, so the call is a call through the field's value -- the
 * same meaning `g = o.f; g(x)` already had. The callee ATTR is stamped exactly
 * as a field read is (aux = the field index, rtype = the field's function
 * type), which is the one fact both backends read to tell it from a method call
 * (velo_ast_call_is_field_value). @p recv is the already-checked receiver
 * type (a struct), @p m its same-named method or NULL.
 *
 * Only a FUNCTION-typed field qualifies: `o.count()` with an int field
 * `count` and a method `count` stays the method call it always was. A
 * struct carrying BOTH a function-typed field and a method of one name is
 * refused at the call rather than silently switching meaning: before this
 * rule `o.f(x)` named the method while `o.f` named the field, so either
 * reading would change some program's answer.
 *
 * Sets *handled when the field rule decided the call (a value call, or the
 * ambiguity error); otherwise the caller resolves the method. */
static type_t
check_call_struct_field_value(tc_t *tc, const velo_ast_node_t *node,
                              const velo_ast_node_t *callee, type_t recv,
                              const velo_ast_node_t *m, bool *handled)
{
    *handled = false;
    if (recv.kind != TY_STRUCT || recv.sdecl == NULL) {
        return scalar(TY_ANY);
    }
    int idx = field_index(recv.sdecl, callee->text, callee->text_len);
    if (idx < 0) {
        return scalar(TY_ANY);
    }
    /* The field type with the struct's type params in scope, substituted
     * with this instance's arguments -- check_expr_attr's own resolution,
     * repeated here rather than re-checking the receiver (it was checked
     * once, by the caller; a second check could re-run a rewrite). */
    const velo_ast_node_t *saved = tc->tparam_scope;
    tc->tparam_scope = recv.sdecl->c;
    type_t ft = tc_field_type(tc, recv.sdecl->items.items[idx]);
    tc->tparam_scope = saved;
    tvar_binding_t *b = tc_bindings_push(tc);
    if (b == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        *handled = true;
        return scalar(TY_ANY);
    }
    int nb = struct_instance_bindings(&recv, b);
    ft = subst(tc, ft, b, nb);
    tc_bindings_pop(tc);
    if (ft.kind != TY_FUNC) {
        return scalar(TY_ANY); /* a non-function field: the method rule */
    }
    *handled = true;
    if (m != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s has both a function-typed field and a method named "
                "'%.*s': `.%.*s(...)` calls the FIELD (a field resolves "
                "before a method), so rename one of them",
                tn(recv), (int)callee->text_len, callee->text,
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    if (!tc_field_reachable(tc, callee, recv.sdecl, callee->text,
                            callee->text_len)) {
        return scalar(TY_ANY);
    }
    annotate(callee, idx); /* the backends read the field by this index */
    record_node_type(tc, callee, ft);
    return check_func_value_call(tc, node, ft);
}

static type_t
check_call_struct_method(tc_t *tc, const velo_ast_node_t *node,
                         const velo_ast_node_t *callee, type_t recv)
{
    tc_comp_note_call(tc, NULL);
    /* The receiver is a concrete struct, an enum (self is an
     * int64 VALUE, never a pointer, but the lookup/bind/substitution
     * logic below is unchanged: an enum is never generic, so
     * struct_instance_bindings/recv_generic below both see an empty
     * tparam list and no-op exactly as they do for a non-generic
     * struct), or a protocol (its declared methods form the callable
     * contract; dispatch stays dynamic). */
    if ((recv.kind != TY_STRUCT && recv.kind != TY_PROTOCOL &&
         recv.kind != TY_ENUM) ||
        recv.sdecl == NULL) {
        if (recv.kind == TY_BYTES) {
            /* A str method on a bytes receiver (docs/bytes-
             * design.md §3): a byte string is not text, so none of the str
             * methods apply — decode() is the way to one (its own arm, with
             * hex(), sits in the method dispatcher above this call). */
            if (name_eq(callee, "encode")) {
                /* The one name whose hint would point back at itself:
                 * a bytes is already bytes. */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "bytes has no method encode() — it is already "
                        "bytes; decode() is the way to a str");
                return scalar(TY_ANY);
            }
            if (name_eq(callee, "len")) {
                /* The other name whose hint would mislead: len(b) works. */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "bytes has no method len() — len(b) is the length");
                return scalar(TY_ANY);
            }
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "bytes has no method %.*s() — decode() first",
                    (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
        char hbuf[160];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "method call requires a struct, enum or protocol, got %s%s",
                tn(recv),
                tc_optional_hint_if(recv, callee->a, hbuf, sizeof hbuf));
        return scalar(TY_ANY);
    }
    const velo_ast_node_t *m =
        method_lookup(recv.sdecl, callee->text, callee->text_len);
    tc_comp_note_call(tc, m);
    {
        bool field_handled = false;
        type_t fr = check_call_struct_field_value(tc, node, callee, recv, m,
                                                  &field_handled);
        if (field_handled) {
            return fr;
        }
    }
    if (m == NULL && recv.kind == TY_STRUCT) {
        const char *slex =
            static_method_lex(tc, recv.sdecl, callee->text, callee->text_len);
        if (slex != NULL &&
            sig_lookup_any(tc, slex, (uint32_t)strlen(slex)) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "'%.*s' is a '@staticmethod' of '%.*s': call it on the "
                    "type, '%.*s.%.*s(...)'",
                    (int)callee->text_len, callee->text,
                    (int)recv.sdecl->text_len, recv.sdecl->text,
                    (int)recv.sdecl->text_len, recv.sdecl->text,
                    (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
    }
    if (m == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s has no method '%.*s'",
                tn(recv), (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    if (!tc_method_reachable(tc, callee, recv.sdecl, callee->text,
                             callee->text_len)) {
        return scalar(TY_ANY);
    }
    if (!callee->derived && method_is_property(m)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s' is a '@property': read it without a call",
                (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    /* Door D4: a `mut self` method (or protocol slot: the
     * slot's spelling is the contract every satisfier matches), or an
     * explicit `__setitem__` call, mutates its receiver, so the receiver's
     * root must be mutable — the immutability rule a field store obeys. An
     * enum's self is never `mut`. */
    if (recv.kind != TY_ENUM && method_mutates_receiver(m)) {
        check_receiver_mutation(tc, callee->a, node, m);
        if (tc->failed) {
            return scalar(TY_ANY);
        }
    }
    /* The method's `T`s resolve against the receiver struct's parameters;
     * its type arguments (from the receiver instance) are substituted into
     * the parameter/return types so a `Box[int]`'s method sees int. */
    bool reached_end = false;
    /* The receiver of a `mut self` method is a `mut` position the body may
     * store an argument into (tc_call_alias_begin). */
    size_t alias_mark = tc_call_alias_begin(tc);
    tc_call_alias_add(tc, callee->a, recv,
                      recv.kind != TY_ENUM && method_mutates_receiver(m));
    type_t mret =
        check_call_struct_method_bind(tc, node, callee, recv, m, &reached_end);
    tc_call_alias_end(tc, alias_mark, false);
    if (!reached_end) {
        return mret;
    }
    /* Resolver annotation for a static backend (the C code generator): a
     * concrete-struct method call records the receiver struct's index (in
     * declaration order) so the backend can emit a direct call without
     * re-deriving the receiver's type. A protocol receiver stays dynamic
     * and is left unannotated (aux < 0). The interpreters ignore this and
     * dispatch on the runtime type.
     *
     * HAZARD (macro hardening MHF-S5's dogfood): this `si` shares the
     * SAME field, `aux`, with `velo_ast_call_kind_t` (a CALL node's OTHER
     * use of `aux`, `record_call_kind` above) — a struct count past 40
     * (routine once a program imports `ast`) can put `si` numerically
     * inside the small TENSOR_* range, and `si` alone (an ATTR-callee
     * CALL) is indistinguishable from a real tensor kernel/view call by
     * VALUE. `compiler.c`/`codegen.c`/`codegen_gate.c` each defend
     * against this by re-checking the callee's NAME and the receiver's
     * recorded TYPE before ever trusting `aux` as a tensor kind
     * (`velo_ast_call_names_tensor_kernel`/`_view`, ast.h) — a new reader
     * of a CALL node's `aux` for ANY purpose must not assume it is
     * exclusively one or the other. */
    if (recv.kind == TY_STRUCT) {
        for (int si = 0; si < tc->nstructs; si++) {
            if (tc->structs[si] == recv.sdecl) {
                annotate(node, si);
                break;
            }
        }
    }
    return mret;
}

/* The str-receiver half of check_call_method (split out
 * because the whole method-call dispatcher was still over budget). */
static type_t
check_call_method_str(tc_t *tc, const velo_ast_node_t *node,
                      const velo_ast_node_t *callee, type_t recv, bool *handled)
{
    *handled = false;
    if (recv.kind == TY_STRING) {
        if (name_eq(callee, "format")) {
            *handled = true;
            return tc_format_method(tc, node);
        }
        /* encode() -> bytes: no encoding argument —
         * a velo str IS UTF-8 bytes, so this is the identity under a new
         * static type. Like chars() it is rewritten to the free form
         * encode(s) and RE-CHECKED (its result kind, bytes, is not a native
         * RET kind), so both backends see the one recorded call kind. */
        if (name_eq(callee, "encode")) {
            if (node->items.count != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "encode() takes no arguments");
                *handled = true;
                return scalar(TY_BYTES);
            }
            if (tc->quiet) {
                *handled = true; /* the provisional pass must not SPLICE */
                return scalar(TY_BYTES);
            }
            if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            return check_call(tc, node); /* the encode() free-form branch */
        }
        /* chars(): the one str method that yields a list (List[char]). It
         * has no native (the RET kinds can't spell List[char]), so — like
         * xs.append(v) — it is rewritten to the free form chars(s) and
         * RE-CHECKED, not routed through str_method_kind. */
        if (name_eq(callee, "chars")) {
            if (node->items.count != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "chars() takes no arguments");
                *handled = true;
                return list_of(elem_ptr(tc, scalar(TY_CHAR)));
            }
            if (tc->quiet) {
                /* The provisional pass must not SPLICE, but its TYPE
                 * must match the real pass (a quiet/real divergence
                 * re-arms inference wrongly): a literal receiver is the
                 * infallible list, a runtime one the ValueError union.
                 * (ambient_error_decl is idempotent — the conversions
                 * already mint it on this pass.) */
                if (callee->a->kind == VELO_AST_STRING) {
                    *handled = true;
                    return list_of(elem_ptr(tc, scalar(TY_CHAR)));
                }
                const velo_ast_node_t *qve =
                    ambient_error_decl(tc, node, "ValueError", "text");
                const type_t *qok =
                    intern(tc, list_of(elem_ptr(tc, scalar(TY_CHAR))));
                if (qve == NULL || qok == NULL) {
                    *handled = true;
                    return scalar(TY_ANY);
                }
                *handled = true;
                return (type_t){.kind = TY_ERRUNION, .elem = qok, .sdecl = qve};
            }
            if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            return check_call(tc, node); /* the chars() free-form branch */
        }
        /* join(): like chars(), the registry cannot express its shape
         * (one arg kind per native; join is (str, List[str])) — it is
         * spliced to the free form join(sep, xs) and typed by its own
         * branch there. */
        if (name_eq(callee, "join")) {
            if (node->items.count != 1) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "join() takes a List[str]");
                *handled = true;
                return scalar(TY_STRING);
            }
            if (tc->quiet) { /* provisional pass must not mutate */
                (void)check_expr(tc, node->items.items[0]);
                *handled = true;
                return scalar(TY_STRING);
            }
            if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            return check_call(tc, node); /* the join() free-form branch */
        }
        /* split(): like chars()/join(), the registry cannot express its
         * shape ((str, str) -> List[str]) — spliced to the free form
         * split(s, sep) and typed by its own branch there. Always plain
         * List[str], never a checked union: an empty sep is a FAULT,
         * decided the way sock_read's bad `max` is (DEC-HTTP-8) rather than an
         * expected-input ValueError, because it is a caller argument-validity
         * mistake, not untrusted data.
         */
        if (name_eq(callee, "split") || name_eq(callee, "rsplit")) {
            if (node->items.count != 1 && node->items.count != 2) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "%.*s() takes a str separator and an optional int "
                        "maxsplit",
                        (int)callee->text_len, callee->text);
                *handled = true;
                return list_of(elem_ptr(tc, scalar(TY_STRING)));
            }
            if (tc->quiet) { /* provisional pass must not mutate */
                for (size_t i = 0; i < node->items.count; i++) {
                    (void)check_expr(tc, node->items.items[i]);
                }
                *handled = true;
                return list_of(elem_ptr(tc, scalar(TY_STRING)));
            }
            if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            return check_call(tc, node); /* the split() free-form branch */
        }
        /* splitlines(): same "not a native RET shape" reason, no
         * arguments and therefore never fallible. */
        if (name_eq(callee, "splitlines")) {
            if (node->items.count != 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                        "splitlines() takes no arguments");
                *handled = true;
                return list_of(elem_ptr(tc, scalar(TY_STRING)));
            }
            if (tc->quiet) {
                *handled = true;
                return list_of(elem_ptr(tc, scalar(TY_STRING)));
            }
            if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
                *handled = true;
                return scalar(TY_ANY);
            }
            *handled = true;
            return check_call(tc, node); /* the splitlines() free-form branch */
        }
        {
            type_t pr = check_call_str_prelude(tc, node, callee, handled);
            if (*handled) {
                return pr;
            }
        }
        int k = str_method_kind(callee->text, callee->text_len);
        if (k < 0 && (name_eq(callee, "decode") || name_eq(callee, "hex"))) {
            /* The bytes methods on a str: the symmetric
             * hint of `b.encode()`'s. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "str has no method %.*s() — it is already a str; "
                    "encode() is the way to bytes",
                    (int)callee->text_len, callee->text);
            *handled = true;
            return scalar(TY_ANY);
        }
        if (k < 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "str has no method '%.*s'",
                    (int)callee->text_len, callee->text);
            *handled = true;
            return scalar(TY_ANY);
        }
        int nat = velo_lang_native_find(callee->text, callee->text_len);
        if (nat < 0) {
            /* str_method_kind and the registry must agree; a name in one
             * but not the other is a build-time bug, not a user error. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "internal: '%.*s' has no native", (int)callee->text_len,
                    callee->text);
            *handled = true;
            return scalar(TY_ANY);
        }
        /* The provisional pass must NOT mutate (a later pass rewrites):
         * check the args for inference and return the native's result type
         * without splicing the receiver in — same discipline as
         * rewrite_eq_dispatch. A str method is never SAME_NUM, so all_int
         * is irrelevant here. */
        if (tc->quiet) {
            for (size_t i = 0; i < node->items.count; i++) {
                check_expr(tc, node->items.items[i]);
            }
            *handled = true;
            return native_ret_type(velo_lang_native_at(nat), false);
        }
        *handled = true;
        type_t r = rewrite_builtin_method(tc, (velo_ast_node_t *)node, k, recv);
        /* `s.replace(old, new)` follows split()'s empty-pattern rule
         * (DEC-533-7 (c), docs/lang/naming.md R32): a LITERAL empty `old`
         * is decided here, at compile time; a runtime one that turns out
         * empty FAULTS on both backends (nat_replace, velo_cgstr_replace).
         * Tested AFTER the rewrite checked the arguments (the receiver is
         * spliced in, so `old` is items[1]), as split's test runs after its
         * check_expr: a const `""` has been folded to a STRING node by then.
         * VELO_AST_STRING's text includes its quotes, so `""` is 2 bytes. */
        if (k == VELO_AST_CALL_BUILTIN_REPLACE && !tc->failed &&
            node->items.count >= 3 &&
            node->items.items[1]->kind == VELO_AST_STRING &&
            node->items.items[1]->text_len == 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "replace()'s old string must not be empty");
        }
        return r;
    }
    return scalar(TY_ANY);
}

/* Does `.copy()` of @p recv (a struct, sum or protocol value: a List, Dict,
 * Set or Array copy only shares its elements) duplicate the fields of a
 * `@nocopy` struct, or of one holding such a value? Reports the refusal at
 * @p at and answers true; a walk a generic variant or implementor left open
 * is deferred to the recorded instances (TC_REACH_COPY). */
static bool
copy_reaches_nocopy(tc_t *tc, type_t recv, const velo_ast_node_t *at)
{
    if (recv.kind != TY_STRUCT && recv.kind != TY_SUM &&
        recv.kind != TY_PROTOCOL) {
        return false;
    }
    type_t hit;
    bool open = false;
    if (!tc_type_reaches_nocopy(tc, recv, &hit, &open)) {
        if (open) {
            tc_defer_reach(tc, TC_REACH_COPY, recv, recv, at);
        }
        return false;
    }
    char any[256];
    if (hit.kind == TY_ANY && tc_reach_gave_up(tc, any, sizeof any)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at, "%s has no .copy(): %s", tn(recv),
                any);
    } else if (recv.kind == TY_STRUCT && recv.sdecl == hit.sdecl) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s is @%s: its state cannot be shared by two values, so it "
                "has no .copy() -- make another",
                tn(recv), VELO_LANG_META_NOCOPY);
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s has no .copy(): it %s %s, which is @%s (its state "
                "cannot be shared by two values) -- make another",
                tn(recv), recv.kind == TY_STRUCT ? "holds" : "can hold",
                tn(hit), VELO_LANG_META_NOCOPY);
    }
    return true;
}

/* `recv.copy()`: the table of docs/mutability-
 * design.md 2.1. A List / Dict / Set / struct / sum / protocol / Array gets a
 * NEW top-level object whose members are SHARED; the result type is the
 * receiver's. A tuple is refused (it is immutable: the copy would be the same
 * value; `.deepcopy()` is its door) and so is every other kind (a str, bytes,
 * scalar or enum is immutable; a handle, channel, file or function is not
 * copyable) -- with the reason, not a bare "no method". The call is then
 * rewritten to the free form `copy(recv)` and RE-CHECKED by the arm in
 * check_call_builtin_dict_set (node->flag stops the free-call rejection), as
 * append/pop/keys are. A receiver of the loose `any` falls through to the
 * ordinary method path (*handled stays false). */
static type_t
check_call_method_copy(tc_t *tc, const velo_ast_node_t *node,
                       const velo_ast_node_t *callee, type_t recv,
                       bool *handled)
{
    *handled = false;
    if (recv.kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    *handled = true;
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "copy() takes no arguments");
        return recv;
    }
    switch (recv.kind) {
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_SUM:
    case TY_PROTOCOL:
    case TY_ARRAY:
        break;
    case TY_STRUCT:
        if (recv.sdecl == NULL || !struct_is_extern(recv.sdecl)) {
            break;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                "%s is a foreign handle: the C library owns the object, so "
                "it has no .copy()",
                tn(recv));
        return recv;
    case TY_TUPLE:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                "a tuple is immutable; .copy() would return the same value "
                "(use .deepcopy() to re-mint a mutable member)");
        return recv;
    default:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                "%s has no method 'copy': .copy() is for lists, dicts, sets, "
                "structs, sums, protocols and arrays (an immutable or "
                "non-copyable value needs none)",
                tn(recv));
        return recv;
    }
    if (copy_reaches_nocopy(tc, recv, callee)) {
        return recv;
    }
    if (tc->quiet) { /* the provisional pass must not splice */
        return recv;
    }
    if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
        return scalar(TY_ANY);
    }
    return check_call(tc, node); /* the copy free-form arm */
}

/* @ref type_deepcopies (typecheck_internal.h). */
bool
type_deepcopies(type_t t)
{
    switch (t.kind) {
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_TUPLE:
    case TY_SUM:
    case TY_PROTOCOL:
    case TY_ARRAY:
        return true;
    case TY_STRUCT:
        return t.sdecl == NULL || !struct_is_extern(t.sdecl);
    default:
        return false;
    }
}

/* `recv.deepcopy()` (DEC-802-5/-6): the 2.1 table's DEEP column.
 * A List / Dict / Set / tuple / struct / sum / protocol / Array gets a fresh
 * value in which every mutable member is re-minted (aliases inside it kept:
 * one seen map per call); the result type is the receiver's. A tuple is
 * admitted here (unlike `.copy()`): a `Tuple[List[int], int]` position is a
 * mutable member a deep copy re-mints. Every other kind is refused with the
 * reason (a str, bytes, scalar or enum is immutable; a handle, channel, file
 * or function is not deep-copyable) -- the `.copy()` arm's wording. Then the
 * MEMBERS: the DEEPCOPY crossing edge's member column (crossing.c, E1's
 * cells) through the reach walk, so a File / Socket at any depth is a
 * compile error here; behind a protocol value it stays the VM's run-time
 * refusal (the DEC-741 (a) residue). Rewritten to the free form and
 * re-checked by check_call_builtin_containers' `deepcopy` arm, as `.copy()`
 * is. A receiver of the loose `any` falls through (*handled stays false). */
static type_t
check_call_method_deepcopy(tc_t *tc, const velo_ast_node_t *node,
                           const velo_ast_node_t *callee, type_t recv,
                           bool *handled)
{
    *handled = false;
    if (recv.kind == TY_ANY) {
        return scalar(TY_ANY);
    }
    *handled = true;
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "deepcopy() takes no arguments");
        return recv;
    }
    if (!type_deepcopies(recv)) {
        if (recv.kind == TY_STRUCT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "%s is a foreign handle: the C library owns the object, "
                    "so it has no .deepcopy()",
                    tn(recv));
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                    "%s has no method 'deepcopy': .deepcopy() is for lists, "
                    "dicts, sets, tuples, structs, sums, protocols and "
                    "arrays (an immutable or non-copyable value needs none)",
                    tn(recv));
        }
        return recv;
    }
    type_t hit;
    if (tc_type_cross_refused(tc, recv, VELO_LANG_CROSS_DEEPCOPY, &hit,
                              callee)) {
        tc_cross_fail(tc, VELO_LANG_CROSS_DEEPCOPY, recv, hit, callee);
        return recv;
    }
    if (tc->quiet) { /* the provisional pass must not splice */
        return recv;
    }
    if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
        return scalar(TY_ANY);
    }
    return check_call(tc, node); /* the deepcopy free-form arm */
}

/* The arguments of xs.reverse() / xs.clear() / xs.sort(): none, except
 * sort's keyword-only `key=` and `reverse=<bool>`, each at most once (the free
 * form takes a lone reverse as its second positional operand; with a key the
 * keywords reach the prelude's `_sort_key`). False after a refusal. */
static bool
list_method_args_ok(tc_t *tc, const velo_ast_node_t *node,
                    const velo_ast_node_t *callee)
{
    bool is_sort = name_eq(callee, "sort");
    bool seen_key = false;
    bool seen_rev = false;
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *a = node->items.items[i];
        bool *seen = !is_sort || a->kind != VELO_AST_KWARG ? NULL
                     : name_eq(a, "key")                   ? &seen_key
                     : name_eq(a, "reverse")               ? &seen_rev
                                                           : NULL;
        if (seen == NULL || *seen) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    is_sort ? "sort() takes only the keyword arguments key= "
                              "and reverse=, each once"
                            : "%.*s() takes no arguments",
                    (int)callee->text_len, callee->text);
            return false;
        }
        *seen = true;
    }
    return true;
}

type_t
check_call_method(tc_t *tc, const velo_ast_node_t *node,
                  const velo_ast_node_t *callee)
{
    /* Method call `obj.m(args)`: the receiver must be a struct with a
     * method `m`; the args (self excluded) are checked against its
     * parameters, and the call has the method's return type. Dispatch is
     * dynamic (both backends resolve on the runtime type). */
    /* A mutating container method through a CONST name: reject BEFORE
     * check_expr folds the const into a throwaway literal (see
     * reject_const_mutation). Keyed on the mutator NAMES — exact here,
     * because a const is never a struct, so a mutator name on a
     * const-rooted receiver can only be the container builtin. */
    if (name_eq(callee, "append") || name_eq(callee, "pop") ||
        name_eq(callee, "add") || name_eq(callee, "remove") ||
        name_eq(callee, "insert") || name_eq(callee, "extend") ||
        name_eq(callee, "update") || name_eq(callee, "reverse") ||
        name_eq(callee, "clear") || name_eq(callee, "sort") ||
        name_eq(callee, "discard") || name_eq(callee, "popitem")) {
        reject_const_mutation(tc, callee->a, node);
    }
    type_t recv = callee->a == tc->checked_recv ? tc->checked_recv_type
                                                : check_expr(tc, callee->a);
    if (recv.kind != TY_STRUCT && recv.kind != TY_PROTOCOL &&
        recv.kind != TY_ENUM && !tc_builtin_is_pure(callee)) {
        tc_comp_note_call(tc, NULL); /* a builtin method that may mutate */
    }
    const velo_ast_node_t *genexp = tc_call_genexp_arg(node);
    if (genexp != NULL) {
        if (recv.kind != TY_STRING || !name_eq(callee, "join")) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, genexp, GENEXP_CONSUMER_ONLY);
            return scalar(TY_ANY);
        }
        if (!tc->quiet) { /* the receiver's type may be provisional */
            tc_genexp_admit((velo_ast_node_t *)genexp);
        }
    }
    if (tc_kind_is_shared(recv.kind)) {
        return tc_shared_method(tc, node, callee, recv);
    }
    if (recv.kind == TY_SERVED_DICT) {
        return tc_served_method(tc, node, callee, recv);
    }
    if (json_sum_to_json_target(callee, recv)) {
        return check_json_sum_to_json_call(tc, node, (velo_ast_node_t *)callee,
                                           recv);
    }
    if (toml_sum_to_toml_target(callee, recv)) {
        return check_toml_sum_to_toml_call(tc, node, (velo_ast_node_t *)callee,
                                           recv);
    }
    /* `.copy()`, the builtin SHALLOW copy (docs/mutability-
     * design.md 2.1): ahead of every receiver-kind arm below, because it is
     * one name over six kinds. A user method of that name cannot exist
     * (check_method refuses it), so there is nothing to shadow. */
    if (name_eq(callee, "copy")) {
        bool copy_handled = false;
        type_t copy_r =
            check_call_method_copy(tc, node, callee, recv, &copy_handled);
        if (copy_handled) {
            return copy_r;
        }
    }
    /* `.deepcopy()`, the builtin DEEP copy: the same position
     * and the same reason as `.copy()` above (check_method refuses a user
     * method of that name too). */
    if (name_eq(callee, "deepcopy")) {
        bool dc_handled = false;
        type_t dc_r =
            check_call_method_deepcopy(tc, node, callee, recv, &dc_handled);
        if (dc_handled) {
            return dc_r;
        }
    }
    /* The BRACKET-LESS view: `t.transpose()`. Its bracketed
     * siblings never reach the ATTR path at all — `t.reshape[2, 3]()` has
     * an INDEX callee, handled by its own arm in check_call — so this is
     * one of the view surface's TWO entry points and both call the same
     * checker. */
    if (recv.kind == TY_ARRAY) {
        bool handled = false;
        type_t vt = check_tensor_view(tc, node, callee, recv, NULL, &handled);
        if (handled) {
            return vt;
        }
        vt = check_tensor_kernel(tc, node, callee, recv, &handled);
        if (handled) {
            return vt;
        }
        vt = check_tensor_nn(tc, node, callee, recv, &handled);
        if (handled) {
            return vt;
        }
        vt = check_array_to_le_bytes(tc, node, callee, recv, &handled);
        if (handled) {
            return vt;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, callee,
                "%s has no method '%.*s'; its views are `reshape[…]()`, "
                "`transpose()`, `flatten()` and `slice[…]()`, its kernels "
                "are " TC_TENSOR_KERNEL_NAMES
                ", and `to_le_bytes()` gives its bytes",
                tn(recv), (int)callee->text_len, callee->text);
        return scalar(TY_ANY);
    }
    /* A built-in type carries its own methods, resolved by receiver type
     * and rewritten to the native call the backends already lower (str for
     * now; list/dict/set follow). A str receiver whose method name is not a
     * str method falls through to the error below. */
    {
        bool arm_handled = false;
        type_t arm_r =
            check_call_method_str(tc, node, callee, recv, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* A bytes receiver carries exactly its conversions, decode() and hex()
     * (docs/bytes-design.md §5): each is rewritten to its free
     * form and RE-CHECKED by its own branch (decode()'s result depends on the
     * RECEIVER — a literal is a plain str, a runtime value the ValueError
     * union — which no native RET kind can spell). Any other name falls to
     * check_call_struct_method's bytes arm, the str-method refusal. */
    if (recv.kind == TY_BYTES &&
        (name_eq(callee, "decode") || name_eq(callee, "hex"))) {
        bool is_decode = name_eq(callee, "decode");
        if (node->items.count != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s() takes no arguments",
                    is_decode ? "decode" : "hex");
            return scalar(TY_STRING);
        }
        if (tc->quiet) {
            /* The provisional pass must not SPLICE, but its TYPE must match
             * the real pass (chars()'s rule): hex() and a literal-receiver
             * decode() are a plain str, a runtime-receiver decode() the
             * union. */
            if (!is_decode || callee->a->kind == VELO_AST_BYTES) {
                return scalar(TY_STRING);
            }
            const velo_ast_node_t *qve =
                ambient_error_decl(tc, node, "ValueError", "text");
            const type_t *qok = intern(tc, scalar(TY_STRING));
            if (qve == NULL || qok == NULL) {
                return scalar(TY_ANY);
            }
            return (type_t){.kind = TY_ERRUNION, .elem = qok, .sdecl = qve};
        }
        if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
            return scalar(TY_ANY);
        }
        return check_call(tc, node); /* the decode()/hex() free-form branch */
    }
    /* A char carries the classification methods (c.isdigit()), sharing the
     * str method's native + BUILTIN kind — the native dispatches on the
     * receiver at runtime, the C backend by the receiver's static type. */
    if (recv.kind == TY_CHAR) {
        int k = char_method_kind(callee->text, callee->text_len);
        if (k < 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "char has no method '%.*s'",
                    (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
        int nat = velo_lang_native_find(callee->text, callee->text_len);
        if (nat < 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "internal: '%.*s' has no native", (int)callee->text_len,
                    callee->text);
            return scalar(TY_ANY);
        }
        if (tc->quiet) {
            for (size_t i = 0; i < node->items.count; i++) {
                check_expr(tc, node->items.items[i]);
            }
            return native_ret_type(velo_lang_native_at(nat), false);
        }
        return rewrite_builtin_method(tc, (velo_ast_node_t *)node, k, recv);
    }
    /* A list/set carries its type-specific mutator as a method:
     * `xs.append(v)` / `s.add(x)`. Unlike a str method (a simple native),
     * these have their own checker branch (the element-type rule), so the
     * call is rewritten to the free form `append(xs, v)` / `add(s, x)` and
     * RE-CHECKED — the flag stops the free-call rejection from firing on
     * the rewrite. Both return None. */
    if (recv.kind == TY_LIST || recv.kind == TY_SET) {
        bool is_pop = name_eq(callee, "pop");
        bool is_remove = name_eq(callee, "remove");
        bool is_search = recv.kind == TY_LIST &&
                         (name_eq(callee, "index") || name_eq(callee, "count"));
        bool is_grow = recv.kind == TY_LIST ? name_eq(callee, "append")
                                            : name_eq(callee, "add");
        bool is_insert = recv.kind == TY_LIST && name_eq(callee, "insert");
        bool is_extend = recv.kind == TY_LIST && name_eq(callee, "extend");
        bool is_listop = recv.kind == TY_LIST ? (name_eq(callee, "reverse") ||
                                                 name_eq(callee, "clear") ||
                                                 name_eq(callee, "sort"))
                                              : name_eq(callee, "clear");
        bool is_discard = recv.kind == TY_SET && name_eq(callee, "discard");
        int bulk_op = 0;
        velo_lang_set_bulk_form_t bulk =
            recv.kind == TY_SET &&
                    velo_lang_set_bulk_is_method(callee->text, callee->text_len)
                ? velo_lang_set_bulk_of(callee->text, callee->text_len,
                                        &bulk_op)
                : VELO_LANG_SET_BULK_NONE;
        if (!is_grow && !is_pop && !is_remove && !is_insert && !is_extend &&
            !is_listop && !is_search && !is_discard &&
            bulk == VELO_LANG_SET_BULK_NONE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s has no method '%.*s'",
                    tn(recv), (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
        if (is_listop && !list_method_args_ok(tc, node, callee)) {
            return scalar(TY_ANY);
        }
        if (tc->quiet) { /* provisional pass must not mutate */
            for (size_t i = 0; i < node->items.count; i++) {
                const velo_ast_node_t *arg = node->items.items[i];
                check_expr(tc, arg->kind == VELO_AST_KWARG ? arg->a : arg);
            }
            return is_search                         ? scalar(TY_INT)
                   : is_pop                          ? deref_or_any(recv.elem)
                   : bulk == VELO_LANG_SET_BULK_NEW  ? recv
                   : bulk == VELO_LANG_SET_BULK_TEST ? scalar(TY_BOOL)
                                                     : scalar(TY_NONE);
        }
        if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
            return scalar(TY_ANY);
        }
        if (is_search) {
            ((velo_ast_node_t *)node)->aux =
                name_eq(callee, "index") ? VELO_AST_CALL_BUILTIN_LIST_INDEX
                                         : VELO_AST_CALL_BUILTIN_LIST_COUNT;
        }
        return check_call(tc, node); /* the special branch per name */
    }
    /* A dict carries the view methods keys()/values()/get() as methods.
     * Like chars(), their result type (a freshly built list, or the value
     * type V) is not a native RET kind, so they rewrite to the free form
     * keys(d)/values(d)/get(d, k, default) and RE-CHECK (node->flag stops
     * the free-call rejection); update() rewrites to the Dict merge's
     * `update(d, o)` (typecheck_set_bulk.c); items() becomes a call of the
     * prelude's `_dict_items`. */
    if (recv.kind == TY_DICT) {
        if (!name_eq(callee, "keys") && !name_eq(callee, "values") &&
            !name_eq(callee, "get") && !name_eq(callee, "update") &&
            !name_eq(callee, "setdefault") && !name_eq(callee, "pop") &&
            !name_eq(callee, "popitem") && !name_eq(callee, "clear") &&
            !name_eq(callee, "items")) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s has no method '%.*s'",
                    tn(recv), (int)callee->text_len, callee->text);
            return scalar(TY_ANY);
        }
        if (tc->quiet) { /* provisional pass must not mutate */
            for (size_t i = 0; i < node->items.count; i++) {
                check_expr(tc, node->items.items[i]);
            }
            if (name_eq(callee, "keys")) {
                return list_of(elem_ptr(tc, deref_or_any(recv.key)));
            }
            if (name_eq(callee, "values")) {
                return list_of(elem_ptr(tc, deref_or_any(recv.elem)));
            }
            if (name_eq(callee, "items")) {
                type_t pair = dict_popitem_type(tc, recv);
                return pair.kind == TY_ANY
                           ? list_of(elem_ptr(tc, scalar(TY_ANY)))
                           : list_of(elem_ptr(tc, pair));
            }
            if (name_eq(callee, "update") || name_eq(callee, "clear")) {
                return scalar(TY_NONE);
            }
            if (name_eq(callee, "popitem")) {
                return dict_popitem_type(tc, recv);
            }
            /* get(), setdefault(), pop() -> V */
            return deref_or_any(recv.elem);
        }
        if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
            return scalar(TY_ANY);
        }
        /* keys/values/get/items/setdefault/update/pop/popitem/clear */
        return check_call(tc, node);
    }
    return check_call_struct_method(tc, node, callee, recv);
}
