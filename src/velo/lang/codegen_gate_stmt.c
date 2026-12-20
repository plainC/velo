/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's STATEMENT gates (split from codegen_gate.c; the
 * family's overview is codegen_gate.c's header, the cross-file seam the gate
 * section of codegen_gate_internal.h): native_stmt_ok and native_block_ok, the
 * error-union match-pattern gate, and the native lazy generators' step-walker
 * gate (the lazy-site classifier and the generator body gate). */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h" /* velo_lang_iter_lazy_pull_lowered */
#include "velo/lang/native.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"  /* velo_lang_type fields (VELO_LT_*) */
#include "velo/lang/value.h" /* VELO_LANG_MAX_ARGS (the lazy binder) */

static bool native_gen_for_ok(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *n,
                              const velo_ast_node_t *call,
                              const velo_ast_node_t *gen);

/* The RECEIVER of a `recv.field [op]= v` STORE: the receiver
 * shapes admitted. The emitter (codegen_stmt_lower.c's ASSIGN/ATTR arm)
 * lowers EVERY receiver ONCE into a hoisted temp for every op, so this
 * predicate only limits which shapes are admitted; single evaluation does
 * not depend on it.
 * IDENT is admitted, and so is a CALL (`mk(r).n = v`, lowered once into the
 * temp like any receiver); an ATTR only if its OWN receiver recursively is (so
 * `lst[i].a.b = v` walks ATTR -> ATTR -> INDEX, the whole chain resolving
 * through the SAME predicate); an INDEX is safe only into a struct-valued
 * list/dict (this keys on the CONTAINER kind, unlike `ct_slot_storable`'s
 * callers, which key on the ELEMENT — this predicate is about the RECEIVER, not
 * what is being stored into it), over any container expression the
 * expression gate admits (`grid[i][j].x = v`: the whole receiver is lowered
 * once into the temp, evaluated left to right). Read by native_stmt_ok's
 * ATTR-store arm (the only caller). */
static bool
attr_store_base_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_IDENT || n->kind == VELO_AST_CALL) {
        return native_expr_ok(cg, mod, n);
    }
    if (n->kind == VELO_AST_ATTR) {
        return n->aux >= 0 && expr_struct(n->a) != NULL &&
               attr_store_base_ok(cg, mod, n->a);
    }
    if (n->kind == VELO_AST_INDEX) {
        cg_ctype_t ct = ctype_of(n->a);
        bool list_struct = ct == CT_LIST_I64;
        bool dict_struct =
            ct == CT_DICT_SI || ct == CT_DICT_II || ct == CT_DICT_STRUCT;
        if (!(list_struct || dict_struct) || expr_struct(n) == NULL) {
            return false;
        }
        return native_expr_ok(cg, mod, n);
    }
    return false;
}

/* Does the struct pattern @p pat -- or every struct alternative of an or
 * @p pat -- name @p subj_sd, the concrete subject's own struct? A pattern of
 * any other kind passes (it is no struct pattern to compare). Read by the
 * match gate's concrete-subject discriminator. */
static bool
struct_arm_names_subject(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *pat,
                         const velo_ast_node_t *subj_sd)
{
    if (pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            if (!struct_arm_names_subject(cg, mod, pat->items.items[i],
                                          subj_sd)) {
                return false;
            }
        }
        return true;
    }
    return pat->aux != VELO_AST_PAT_STRUCT ||
           pattern_struct_decl(cg, mod, pat) == subj_sd;
}

bool
cg_struct_arm_names_subject(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *subject,
                            const velo_ast_node_t *pat)
{
    return struct_arm_names_subject(
        cg, mod, pat, subject->rtype != NULL ? subject->rtype->sdecl : NULL);
}

bool
cg_struct_capture_ok(const velo_ast_node_t *subject, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pat->aux != VELO_AST_PAT_CAPTURE ||
        (pat->a != NULL && pat->a->kind != VELO_AST_TYPE)) {
        return false;
    }
    const struct velo_lang_type *ct =
        pat->rtype != NULL ? tsubst_resolve(pat->rtype) : NULL;
    return ct != NULL && subject->rtype != NULL &&
           ctype_of_type(ct) == CT_STRUCT && ct->sdecl == subject->rtype->sdecl;
}

/* `xs[i] &= b` / `|=` / `^=` on a bool slot: the slot holds 0/1 and the
 * read-modify-write keeps it 0/1 (the checker admits no other operator on a
 * bool element). */
static bool
aug_bool_bitop(const velo_ast_node_t *n, cg_ctype_t slot_ct)
{
    return slot_ct == CT_BOOL &&
           velo_token_is_bool_bitop(velo_token_augassign_binop(n->op));
}

bool
native_stmt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* `parallel for`/`parallel while` is not lowered natively. Decline it so a
     * program containing one falls back to the VM cleanly, rather than the
     * emitter walking into an unbuilt arm. The eager native_block_ok walk
     * reaches this for every statement, so one arm here declines the whole
     * task. */
    if ((n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) &&
        n->is_parallel) {
        return CG_DECLINE(n, "'parallel for' is not yet lowered natively");
    }
    if (((n->kind == VELO_AST_LET || n->kind == VELO_AST_ASSIGN) &&
         node_is_served_op(n->b)) ||
        (n->kind == VELO_AST_EXPR_STMT && node_is_served_op(n->a))) {
        return cg_served_park_ok(cg, mod, n);
    }
    switch (n->kind) {
    case VELO_AST_LET: {
        cg_ctype_t lt =
            n->a != NULL ? annotation_ctype(cg, n->a) : ctype_of(n->b);
        const char *fn_why =
            n->a != NULL
                ? fn_value_slot_decline(
                      cg, n->a->rtype, n->b,
                      "a function value is bound to a declaration of a wider "
                      "function type (no adapter is lowered for it yet)")
                : NULL;
        if (fn_why != NULL) {
            return CG_DECLINE(n, fn_why);
        }
        /* A comprehension RHS is built directly into the target local (a native
         * list/set/dict); its target type must match the comprehension kind. */
        if (cg_comp_of(n->b, NULL) != NULL) {
            return ct_is_native(lt) && lt == comp_target_ctype(n->b) &&
                   native_comprehension_bound_ok(cg, mod, n->b);
        }
        /* `v: int = recv(ch)` — a channel recv PARKS the task, so like the
         * socket park above it lowers only as a park in an async task's state
         * machine, never through native_expr_ok. recv_bind_ok is the shape
         * rule the recv LOOP's first statement goes through too. */
        if (n->b != NULL && node_is_chan_recv(n->b)) {
            return recv_bind_ok(cg, mod, n);
        }
        /* A blocking socket op — `c: Socket = accept(s)` / `msg: str =
         * sock_recv(c)` / `n: int = sock_write(s, data, timeout=...)` (the
         * TIMED write) — parks the task, so it lowers only as a
         * LET-rhs park in an async task's state machine (not via native_
         * expr_ok). See socket_park_bind_ok (shared with the ASSIGN arm
         * below) for the shape rule, including sock_read. @p
         * lt is deliberately unused here: like recv_bind_ok's identical
         * choice, the call's OWN rtype is the target type (the checker
         * already guarantees an explicit annotation agrees with it). */
        if (n->b != NULL && node_is_socket_park(n->b)) {
            (void)lt;
            return socket_park_bind_ok(cg, mod, n->b);
        }
        /* `c: TlsConn = accept_tls(ctx, s)` / `got = read_tls(c, 256)` — the
         * `tls` twin of the socket arm above. Two of the
         * five do not themselves wait, but all five lower through the same
         * emitted state machine, so all five are admitted here and nowhere
         * else. @p lt is unused for the same reason: the call's own rtype (the
         * `! TlsError` union) is the target type.
         *
         * The AUTHORITATIVE tls_park_kind_of, not a bare-name test: cg/mod are
         * already in scope here, and this arm's OWN decline path
         * (tls_park_bind_ok's `VELO_NAT_PARK_NONE` case) would otherwise
         * catch and hard-decline a user task merely named e.g. `read_tls`
         * instead of falling through to the plain-call arm below — the
         * gate's equivalent of the codegen_async.c emitter-dispatch fix
         * (see codegen_classify.c's tls_park_kind_of doc). */
        if (n->b != NULL &&
            tls_park_kind_of(cg, mod, n->b) != VELO_NAT_PARK_NONE) {
            (void)lt;
            return tls_park_bind_ok(cg, mod, n->b);
        }
        /* `v: int = slow(7)` — a ROOT-position sync call to an ASYNC task
         * (the sync-call-to-async ruling): parks like the socket LET above,
         * lowered as spawn + immediate await in the state machine.
         * call_to_async_ok fences args (immutable-shareable only) and the
         * result (scalar/str); nested calls stay declined via
         * native_expr_ok's async-callee reject. */
        if (n->b != NULL && node_is_async_user_call(cg, mod, n->b)) {
            return ct_is_native(lt) && async_call_bind_type_ok(cg, mod, n) &&
                   call_to_async_ok(cg, mod, n->b);
        }
        /* `x: T = f() !` — a TRYPROP root: the emitter hoists the union
         * into a temp and propagates before the binding (a ROOT position
         * only; a nested `!` is stmt_nested_tryprop's, just below). */
        if (n->b != NULL && n->b->kind == VELO_AST_TRYPROP) {
            return ct_is_native(lt) && native_tryprop_root_ok(cg, mod, n->b);
        }
        /* `x: T = f()! + 1` — a NESTED `!`, hoisted ahead of
         * the binding (stmt_nested_tryprop's shapes). */
        if (stmt_nested_tryprop(cg, mod, n) != NULL) {
            return ct_is_native(lt);
        }
        if (n->b == NULL) {
            /* `mut f: T` with no value: the checker makes every
             * read wait for an assignment on every path, so the
             * emitter binds the name and emits NOTHING -- the hoisted
             * declaration is already the zero value. */
            return ct_is_native(lt);
        }
        if (!ct_is_native(lt)) {
            return type_is_tuple_holding_uniform_tuple(n->b->rtype)
                       ? CG_DECLINE(n, "a mixed-type tuple holding a "
                                       "same-typed tuple of this element type "
                                       "has no native shape")
                       : false;
        }
        return native_expr_ok(cg, mod, n->b);
    }
    case VELO_AST_ASSIGN:
        /* `v = recv(ch)` — the ASSIGN twin of the LET recv arm above: a park,
         * admitted by shape (recv_bind_ok) rather than as an expression. This
         * arm answers for ANY recv right-hand side, so `obj.f = recv(ch)` and
         * `xs[i] = recv(ch)` do not reach the field / index-write arms
         * below — recv_bind_ok declines them (its target must be a plain name),
         * which is what those arms did too, so the answer is unchanged. */
        if (n->b != NULL && node_is_chan_recv(n->b)) {
            return recv_bind_ok(cg, mod, n);
        }
        const char *fn_why =
            n->op == VELO_TOK_ASSIGN
                ? fn_value_slot_decline(
                      cg, n->a->rtype, n->b,
                      "a function value is assigned to a target of a wider "
                      "function type (no adapter is lowered for it yet)")
                : NULL;
        if (fn_why != NULL) {
            return CG_DECLINE(n, fn_why);
        }
        /* `v = accept(s)` / `v = sock_recv(c)` / `v = sock_read(c, max)` /
         * `v = sock_write(s, data, timeout=...)` (the TIMED write) — the ASSIGN
         * twin of the LET socket-park arm above, same reason: the checker
         * treats a bare unannotated `name = expr` as this kind (parser.c), not
         * VELO_AST_LET, so these bound without an explicit type annotation (the
         * natural spelling for a value that is then `match`ed rather than
         * immediately used) would otherwise reach no park arm at all. Plain `=`
         * to a bare name only — a park result is never a valid `+=`/`-=`
         * operand (Socket/an error union is not numeric; the checker already
         * refuses that), and `obj.f = accept(s)` / `xs[i] = sock_recv(c)` have
         * no walker arm, mirroring recv_bind_ok's identical target restriction.
         */
        if (n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
            n->b != NULL && node_is_socket_park(n->b)) {
            return socket_park_bind_ok(cg, mod, n->b);
        }
        /* `tc = accept_tls(ctx, s)` — the ASSIGN twin of the LET `tls` arm
         * above, and there for the reason the socket one is: an unannotated
         * `name = expr` is an ASSIGN, not a LET (parser.c), and that is the
         * natural spelling for a union that is then `match`ed. Plain `=` to a
         * bare name only, exactly as the socket arm restricts itself.
         *
         * The authoritative resolver, same reason as the LET arm above. */
        if (n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
            n->b != NULL &&
            tls_park_kind_of(cg, mod, n->b) != VELO_NAT_PARK_NONE) {
            return tls_park_bind_ok(cg, mod, n->b);
        }
        /* `recv.field = v` — a concrete-field write (only plain `=`, aux >= 0;
         * an augmented field assign / reflection target -> boxed). Every
         * admitted receiver, for every op, lowers ONCE into the emitter's
         * hoisted `velo__lv` temp (NULL-fault on None); attr_store_base_ok
         * limits which receiver shapes are admitted. */
        if (n->a->kind == VELO_AST_ATTR) {
            if (n->b != NULL && n->b->kind == VELO_AST_TRYPROP) {
                /* `t.f = g()!`: the `!` is hoisted ahead of the store
                 * (stmt_nested_tryprop), the store reads its ok half. */
                return stmt_nested_tryprop(cg, mod, n) != NULL &&
                       expr_struct(n->a->a) != NULL &&
                       attr_store_base_ok(cg, mod, n->a->a);
            }
            /* Plain `=` writes any native field; `+=`/`-=` are numeric only
             * (the checker already rejects an augmented write to a non-number).
             */
            return n->a->aux >= 0 &&
                   (n->op == VELO_TOK_ASSIGN ||
                    velo_token_is_augassign(n->op)) &&
                   expr_struct(n->a->a) != NULL &&
                   attr_store_base_ok(cg, mod, n->a->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* `place[k] [op]= v` — a native subscript-assign. The block admits a
         * dict entry write (str- or int-keyed, handled first) and a bounds-
         * checked int-list element write, each emitted as a statement block, so
         * the base can be any side-effect-free place expression, or an
         * element READ (`a[i][j] = v`, the emitter evaluates it
         * once into a temp and guards the store on the fault latch). */
        if (n->a->kind == VELO_AST_INDEX && ctype_of(n->a->a) == CT_SHARED) {
            return cg_shared_stmt_ok(cg, mod, n);
        }
        if (n->a->kind == VELO_AST_INDEX) {
            /* A root `!` in the key or the value is hoisted ahead of the store
             * (subscript_store_tryprop, which has vetted its operand); the
             * store reads its ok half, so it is admitted as a read here. */
            const velo_ast_node_t *tp = subscript_store_tryprop(cg, mod, n);
            /* `d[k] [op]= v` — a dict entry write, str-keyed (CT_DICT_SI) or
             * int-keyed (CT_DICT_II): plain = inserts/updates a slot-storable
             * value, += / -= need an existing key and an int/float value. The
             * key type is the only difference between the two (str vs int); the
             * value slot handling is identical. */
            if (ctype_of(n->a->a) == CT_DICT_SI ||
                ctype_of(n->a->a) == CT_DICT_II ||
                ctype_of(n->a->a) == CT_DICT_STRUCT) {
                bool place =
                    (n->a->a->kind == VELO_AST_IDENT ||
                     n->a->a->kind == VELO_AST_ATTR ||
                     n->a->a->kind == VELO_AST_INDEX) &&
                    ct_dict_key_ok(ctype_of(n->a->a),
                                   keyed_arg_ctype(n->a->a, n->a->b)) &&
                    native_expr_ok(cg, mod, n->a->a) &&
                    (n->a->b == tp || native_expr_ok(cg, mod, n->a->b)) &&
                    (n->b == tp || native_expr_ok(cg, mod, n->b));
                if (n->op == VELO_TOK_ASSIGN) {
                    /* Review finding (LG-S2): `ctype_of(n->b)` is the RHS's
                     * OWN type, which is CT_OTHER for a bare `None` (TY_NONE
                     * has no ctype_of_type arm) regardless of the dict's
                     * VALUE type — so `d[k] = None` on a Dict[str, Shape]
                     * declined even though `d[k] = Circle(3)` and the
                     * literal both lower. Checked against the dict's own
                     * value ctype instead, exactly as the list index-assign
                     * arm already does (container_elem_ctype(idx->a), not
                     * ctype_of(rhs)) and the dict-literal arm now does too. */
                    cg_ctype_t dv_ct = container_elem_ctype(n->a->a);
                    /* `n->b != NULL` is defensive (an ASSIGN's RHS is never
                     * absent from a well-formed parse), added because
                     * clang-analyzer's NullDereference check flagged the
                     * direct `n->b->kind` read as reachable with n->b == NULL
                     * — it cannot see through the `native_expr_ok(cg, mod,
                     * n->b)` call a few lines above that already assumes the
                     * same guarantee, so a DIRECT field access right after an
                     * OPAQUE one is exactly where it looks. Same shape as the
                     * CT_TUPLE render-arm guard this commit added elsewhere;
                     * changes no behavior. */
                    bool val_storable =
                        n->b != NULL && n->b->kind == VELO_AST_NONE
                            ? container_elem_takes_none(n->a->a)
                            : ct_slot_storable(dv_ct);
                    return place && val_storable;
                }
                /* += / -= run in-place on the value slot: an int slot directly,
                 * a float slot through slot_to_f64/f64_to_slot, a bool slot
                 * (0/1) only under `&= |= ^=`, which keep it 0/1. */
                cg_ctype_t dv = container_elem_ctype(n->a->a);
                return place &&
                       (dv == CT_INT || dv == CT_FLOAT ||
                        aug_bool_bitop(n, dv)) &&
                       (velo_token_is_augassign(n->op));
            }
            /* `a[i] [op]= v` — an Array element write. The
             * accepted RHS is the format's WIDENED compute type, which is what
             * the checker typed it as, so this reads the same class the read
             * arm and the emitter read. `+=` / `-=` are a read-modify-write
             * through the same pair of accessors. */
            if (ctype_of(n->a->a) == CT_ARRAY) {
                cg_ctype_t ae = ctype_of(n->a);
                if ((ae != CT_INT && ae != CT_FLOAT) ||
                    (n->op != VELO_TOK_ASSIGN &&
                     !velo_token_is_augassign(n->op)) ||
                    !native_expr_ok(cg, mod, n->a->a) ||
                    !(n->b == tp || native_expr_ok(cg, mod, n->b))) {
                    return false;
                }
                /* Every axis — the read arm's note applies verbatim. */
                for (size_t i = 0; i < 1 + n->a->items.count; i++) {
                    const velo_ast_node_t *ix =
                        i == 0 ? n->a->b : n->a->items.items[i - 1];
                    if (!ct_is_int_like(ctype_of(ix)) ||
                        !(ix == tp || native_expr_ok(cg, mod, ix))) {
                        return false;
                    }
                }
                return true;
            }
            /* `xs[i] [op]= v` — a native list element write. The index is an
             * int; the element type drives the slot store. A plain `=` stores
             * ANY slot-storable element (a str/struct pointer as int64, the
             * same as append), so it matches append's ct_slot_storable gate;
             * `+=`/
             * `-=` are arithmetic, so those stay int/float only. */
            cg_ctype_t le = container_elem_ctype(n->a->a);
            bool elem_ok =
                n->op == VELO_TOK_ASSIGN
                    ? ct_slot_storable(le)
                    : (le == CT_INT || le == CT_FLOAT || aug_bool_bitop(n, le));
            return ctype_of(n->a->a) == CT_LIST_I64 &&
                   (n->a->a->kind == VELO_AST_IDENT ||
                    n->a->a->kind == VELO_AST_ATTR ||
                    n->a->a->kind == VELO_AST_INDEX) &&
                   ctype_of(n->a->b) == CT_INT && elem_ok &&
                   (n->op == VELO_TOK_ASSIGN ||
                    velo_token_is_augassign(n->op)) &&
                   native_expr_ok(cg, mod, n->a->a) &&
                   (n->a->b == tp || native_expr_ok(cg, mod, n->a->b)) &&
                   (n->b == tp || native_expr_ok(cg, mod, n->b));
        }
        /* `x = slow(7)` — the ASSIGN twin of the LET async-call root. */
        if (n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
            n->b != NULL && node_is_async_user_call(cg, mod, n->b)) {
            return async_call_bind_type_ok(cg, mod, n) &&
                   call_to_async_ok(cg, mod, n->b);
        }
        /* `x = [… for …]` — a comprehension built directly into the target
         * local, the same as the LET-rhs case above (the target's inferred type
         * must match the comprehension kind). */
        if (n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
            cg_comp_of(n->b, NULL) != NULL) {
            cg_ctype_t lt = ctype_of(n->b);
            return ct_is_native(lt) && lt == comp_target_ctype(n->b) &&
                   native_comprehension_bound_ok(cg, mod, n->b);
        }
        if (n->b != NULL && n->b->kind == VELO_AST_TRYPROP &&
            n->op == VELO_TOK_ASSIGN) {
            /* `x = f() !` — same TRYPROP-root admission as a LET. */
            return n->a->kind == VELO_AST_IDENT &&
                   native_tryprop_root_ok(cg, mod, n->b);
        }
        /* `x = x + f()!` — a NESTED `!`, and `x += f()!`
         * (the root `!` of an augmented assignment is nested in
         * the implied `x = x + …`); the predicate itself requires the
         * plain-name target and the three ops below. */
        if (stmt_nested_tryprop(cg, mod, n) != NULL) {
            return true;
        }
        /* a None-typed value stored to a plain name. Two shapes,
         * both uncompilable C if admitted:
         *  - a REBINDING (the checker's binding stamp is on the target,
         *    n->a->rtype): `mut v = 4; v = None` retypes the inferred local
         *    AT None. binding_ctype would mint an `int64_t` and
         *    the emitter store a NULL into it. Only a nullable target
         *    (struct, sum, protocol: ct_slot_takes_none, the one predicate)
         *    admits a None value.
         *  - a FRESH binding of a None-returning USER task call (no stamp,
         *    a CALL_USER_TASK): `w = noop(1)` would declare an `int64_t w` and
         *    assign a void call to it. A builtin that answers None
         *    (`wr = sock_send(..)`) is NOT this shape
         *    and keeps lowering.
         * A decline, never a mislowering. */
        if (n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
            n->b != NULL && expr_is_none_typed(n->b)) {
            if (n->a->rtype != NULL
                    ? !(ct_slot_takes_none(ctype_of(n->a)) ||
                        ctype_of(n->a) == CT_OPTIONAL || node_is_nullable(n->a))
                    : call_is_user_task(n->b)) {
                return CG_DECLINE(n, "a None is stored into a local whose "
                                     "slot cannot hold None (a rebinding "
                                     "at None, or a fresh binding of a "
                                     "None-returning task call)");
            }
        }
        return n->a->kind == VELO_AST_IDENT &&
               (n->op == VELO_TOK_ASSIGN || velo_token_is_augassign(n->op)) &&
               native_expr_ok(cg, mod, n->b);
    case VELO_AST_RETURN: {
        /* The declared return slot is the gated declaration's
         * (cg_decline_scope_decl: the task, or a struct method); a function
         * value returned through a wider function type has no adapter
         * (fn_value_fits_slot). */
        const velo_ast_node_t *scope = cg_decline_scope_decl();
        const char *fn_why =
            scope != NULL && scope->kind == VELO_AST_TASK_DECL
                ? fn_value_slot_decline(
                      cg, task_ret_type(scope), n->a,
                      "a function value is returned through a wider declared "
                      "function type (no adapter is lowered for it yet)")
                : NULL;
        if (fn_why != NULL) {
            return CG_DECLINE(n, fn_why);
        }
        /* a `None ! E` task returns no ok VALUE, so its ok-wrap
         * (lower_eu_return_value) spells none. Admitted: a bare `return`,
         * `return None`, a `!` root and a union passed through; a
         * None-typed call (`return h()`) would have to run first and
         * declines by name. */
        if (scope != NULL && n->a != NULL &&
            eu_ok_is_none(task_ret_type(scope)) &&
            n->a->kind != VELO_AST_NONE && n->a->kind != VELO_AST_TRYPROP &&
            ctype_of(n->a) != CT_ERRUNION) {
            return CG_DECLINE(n, "a `None ! E` task returns a None-typed "
                                 "expression other than the literal; only "
                                 "`return`, `return None` and a union lower "
                                 "natively");
        }
    }
        /* A value-less `return` (only valid in a None/void task, or a
         * generator's exhaustion) is native. `return f() !` is a TRYPROP
         * root. */
        if (n->a != NULL && n->a->kind == VELO_AST_TRYPROP) {
            return native_tryprop_discard_ok(cg, mod, n->a);
        }
        /* `return sock_send(c, msg)`: ph_stmt hoists the send into a binding
         * ahead of the return; the operands' shape rule is the bare
         * statement's. */
        if (n->a != NULL && node_is_sock_send_call(n->a)) {
            return sock_send_stmt_ok(cg, mod, n->a);
        }
        /* `return [comp]` — annotated or not (an unannotated
         * one has the checker infer the task's return type FROM this very
         * return, so it is always the comprehension's own container type;
         * never a sum/protocol needing the {tag, obj} wrap: ctype_of(n->a)
         * here IS the comprehension's rtype, the identical derivation
         * binding_ctype's own LET-without-annotation arm uses for a bound
         * comprehension). Hoisted into a hidden temp before the return,
         * exactly like a bound `zs = [...]; return zs` already lowers — so
         * admission is native_comprehension_ok, the same predicate the
         * LET/ASSIGN statement arms already gate a bound comprehension on,
         * not native_expr_ok (which has no VELO_AST_COMPREHENSION case by
         * design — see the `for`-iterable widening just above for the
         * matching iterable-position rule).
         *
         * UNLIKE the LET/ASSIGN arms, this does NOT also cross-check
         * against the enclosing task's own return ctype
         * (task_ret_ctype) — that check exists there because a LET's
         * DECLARED target type could, in principle, disagree with its
         * RHS's container shape (`ct_is_native(lt) && lt ==
         * comp_target_ctype(n->b)`). A `return`, by contrast, has no
         * separate declared slot to disagree with: an ANNOTATED task
         * return type is checked by the type checker against the literal
         * comprehension's own shape for an EXACT container-kind match
         * (List/Set/Dict) before this gate ever runs, and a sum/protocol
         * return type can never BE one of those shapes (a sum's runtime
         * representation is always struct-based, per VELO_LT_SUM's own
         * doc) — so there is no checker-legal annotated return this arm
         * could wrongly admit. */
        if (cg_comp_of(n->a, NULL) != NULL) {
            return native_comprehension_bound_ok(cg, mod, n->a);
        }
        /* `return f(...)` over a parking task — hoisted.
         * `return f()! + 1`, a NESTED `!` — hoisted too. */
        return n->a == NULL || hoisted_async_call_ok(cg, mod, n) ||
               stmt_nested_tryprop(cg, mod, n) != NULL ||
               native_expr_ok(cg, mod, n->a);
    case VELO_AST_FAIL:
        /* `fail E(...)` — the error value is a struct construction; the
         * enclosing task's fallibility is the checker's guarantee. */
        return native_expr_ok(cg, mod, n->a);
    case VELO_AST_DEFER:
        /* The body re-emits at every exit edge — plain statements only
         * (parser: any block depth; checker: no top-level
         * defer, no errdefer, no return/fail/! inside). */
        return native_block_ok(cg, mod, n->b);
    case VELO_AST_YIELD:
        /* Only reachable inside a generator body (`-> yields T`); the value
         * appends into the minted collector, so it must
         * be a native expression. The task's List[T] return type already
         * gates the element's nativeness. */
        return n->a != NULL && native_expr_ok(cg, mod, n->a);
    case VELO_AST_IF:
        /* a condition that is a sync call to a parking task is
         * hoisted (hoisted_async_call_ok) — asked FIRST, so native_expr_ok's
         * "no plain symbol" refusal never prints for an admitted shape. */
        return ctype_of(n->a) == CT_BOOL &&
               (hoisted_async_call_ok(cg, mod, n) ||
                stmt_tryprop_park_prop(cg, mod, n) != NULL ||
                native_expr_ok(cg, mod, n->a)) &&
               native_block_ok(cg, mod, n->b) &&
               (n->c == NULL ||
                (n->c->kind == VELO_AST_IF ? native_stmt_ok(cg, mod, n->c)
                                           : native_block_ok(cg, mod, n->c)));
    case VELO_AST_WHILE:
        /* A `coop while` yields mid-loop (OP_COOP_TICK on the VM); natively it
         * lowers to a self-looping cooperative-yield state (async state
         * machine), admitted here so the task's block gate passes. A shape the
         * emitter can't lower (nested park, break/continue, …) declines and the
         * task boxes to the VM. */
        if (n->flag) {
            return native_coop_while_ok(cg, mod, n, /*in_domain=*/false);
        }
        /* A `while` whose first body statement is a `recv` binding and whose
         * tail is park-free parks each iteration (a channel recv-loop); the
         * async lowering re-enters at the recv on resume. A recv-first loop
         * whose tail parks falls through to the ordinary block
         * check, like any other park loop (the task-level gate then picks
         * native_park_loop_ok). */
        if (while_lowers_as_recv_loop(cg, mod, n)) {
            return true;
        }
        return ctype_of(n->a) == CT_BOOL && native_expr_ok(cg, mod, n->a) &&
               native_block_ok(cg, mod, n->b);
    case VELO_AST_FOR: {
        /* TOTAL multi-target guard, ahead of every dispatch (coop, lazy
         * generator, plain): `for k, v` lowers ONLY over a dict with one
         * native-ctyped extra target — a coop/generator dispatch below
         * never inspects items, so admitting one there would silently
         * drop the value bind. */
        if (n->items.count > 0 &&
            !((ctype_of(n->b) == CT_DICT_SI || ctype_of(n->b) == CT_DICT_II ||
               ctype_of(n->b) == CT_DICT_STRUCT) &&
              n->items.count == 1 &&
              ct_is_native(ctype_of(n->items.items[0])))) {
            return CG_DECLINE(n, "a multi-target `for` lowers only over a dict "
                                 "with one native-typed value target");
        }
        /* A `coop for` yields mid-loop (OP_COOP_TICK on the VM); a range coop
         * for lowers natively to a self-looping cooperative-yield state (async
         * state machine), admitted here so the task's block gate passes. A
         * shape the emitter can't lower (a non-range iterable, a
         * computed/negative step, a nested park, break/continue) declines and
         * the task boxes. */
        if (n->flag) {
            return native_coop_for_ok(cg, mod, n, /*in_domain=*/false);
        }
        /* `for x in range(...)` (int var); `for x in <List[int]>` /
         * `<Set[int]>` (int element var); `for k in <Dict[str,int]>` /
         * `<Dict[int,int]>` (the keys); `for c in <str>` (each char as a
         * 1-byte string); or `for x in <rank-1 Array/Tensor>` (the element
         * WIDENED through the per-dtype accessor — ITER-ARRAY, DEC-ITER-3).
         * A rank>1 Array/Tensor never reaches here: the checker's
         * iter_elem_type refuses it before either backend sees the `for`. */
        const velo_ast_node_t *lcall = NULL;
        const velo_ast_node_t *lgen = native_gen_lazy_callee(n->b, &lcall);
        if (lgen != NULL) {
            /* A LAZY generator for-in: the site lowers through the step
             * machine, so the generator's body must pass the step-walker
             * gate — else the program declines (boxes; the VM is lazy
             * there too, so semantics stay one thing). The UNWRAPPED call
             * rides along rather than being re-derived: one classifier run
             * per site, and native_gen_for_ok is spared a second copy of
             * the `!` unwrap it must not own. */
            return native_gen_for_ok(cg, mod, n, lcall, lgen);
        }
        cg_ctype_t it = ctype_of(n->b);
        /* coop_for_iter_ctype_ok, NOT a second inline copy of its ctype set:
         * this arm and the coop path below admit the identical set, and two
         * copies would drift (see @ref coop_for_iter_ctype_ok's own doc).
         * CT_FILE is DELIBERATELY NOT folded into that predicate: every other
         * member is index/length-driven (re-read a `->velo__len`-shaped bound
         * each step), which is exactly what the coop/resumable family
         * (for_indexed_resumable_ok and its readers) needs to persist across a
         * scheduler yield — a File has neither; its OWN read cursor is the
         * state, so a `coop for line in f:` or a File-for inside a body that
         * itself parks stays a named DECLINE (below / native_coop_for_ok). Only
         * the plain, park-free loop (this arm) lowers today — straight-line,
         * like every other member here, but its emitter
         * (lower_native_loop_open's CT_FILE arm) uses the SAME
         * latch-in-the-condition idiom the lazy-generator pull above uses, for
         * the same reason: a fault can happen on every step (a read error),
         * where every other member's step here never faults. */
        /* an INLINE comprehension as the iterable itself
         * (`for x in [f(y) for y in ys]:`) has no single-expression native
         * form — building it needs a full loop, not one C expression — so
         * native_expr_ok (which has no VELO_AST_COMPREHENSION case, by
         * design: a comprehension only ever lowers via the LET/ASSIGN
         * statement arms above, which call lower_native_comprehension
         * directly) always refused it here. The emitter HOISTS such an
         * iterable into a hidden statement-scoped temp before the loop
         * (lower_native_loop_open), exactly like a bound `zs = [...]; for x
         * in zs:` already lowers — so admission is native_comprehension_ok
         * itself (the same predicate the LET/ASSIGN arms use), not
         * native_expr_ok, with coop_for_iter_ctype_ok still fencing the
         * RESULT to the same container-ctype set every other disjunct here
         * fences its iterable to.
         *
         * A loop whose body PARKS is admitted. The
         * plain hoist (hoist_comprehension_stmt into a BLOCK-scoped C local)
         * does not survive a suspend/resume, so emit_async_loop needs a hoist
         * of its own (without one, a program reaches lower_native_expr's
         * VELO_AST_COMPREHENSION arm with no substitution armed: cg_fail,
         * not a decline). emit_async_loop evaluates every non-name
         * iterable ONCE into a persisted field (for_iter_hoists), arming
         * the comprehension substitution itself, and the resumable gates
         * (native_park_loop_ok / native_coop_for_ok, through
         * for_indexed_resumable_ok) vet the comprehension the same way. */
        bool iter_ok =
            native_range_ok(cg, mod, n) ||
            (coop_for_iter_ctype_ok(it) && native_expr_ok(cg, mod, n->b)) ||
            (it == CT_FILE && native_expr_ok(cg, mod, n->b)) ||
            /* `for x in ch`, a loop-head recv park (the park
             * loop's own gate, native_park_loop_ok, vets the async body). */
            (it == CT_CHAN && chan_for_ok(cg, mod, n)) ||
            (coop_for_iter_ctype_ok(it) && cg_comp_of(n->b, NULL) != NULL &&
             native_comprehension_ok(cg, mod, n->b));
        if (!iter_ok) {
            /* XG3 (the decline-funnel split): this arm fed the generic
             * block-level catch-all, and the census's held-range row was
             * indistinguishable from every other refused iterable in a
             * --why-not-native trace. Two named rules: the HELD range
             * (the for header inlines only a range(...) CALL — a range
             * VALUE has no native representation; the census's parked
             * row) and the general unsupported-iterable shape. */
            const struct velo_lang_type *irt = tsubst_resolve(n->b->rtype);
            /* NOT a range(...) call written here: the review planted a
             * range_args_ok narrowing and the in-header call printed the
             * HELD message — key the claim on the syntactic form it makes
             * so it is true by construction. */
            if (irt != NULL && irt->kind == VELO_LT_RANGE &&
                !call_is(n->b, VELO_AST_CALL_BUILTIN_RANGE)) {
                return CG_DECLINE(n, "iterating a HELD range value does not "
                                     "lower — only a range(...) call written "
                                     "in the for header inlines");
            }
            /* ITER-CHAN (lowered): a
             * `for msg in ch` is a LOOP-HEAD recv park whose closed-and-
             * drained edge ends the loop (emit_async_chan_for, the clean-end
             * form of emit_async_recv_park_into). What reaches here is a
             * channel `for` chan_for_ok refused: a request
             * channel, a channel that is not a bare name or that the body
             * rebinds (chan_for_ok names that one), or an element that does
             * not cross the task boundary. */
            if (it == CT_CHAN) {
                return CG_DECLINE(
                    n, "this `for` over a channel does not lower natively "
                       "(a bare, un-rebound channel NAME of a non-request "
                       "channel whose element is a scalar or crosses the task "
                       "boundary)");
            }
            /* Name the ELEMENT, because the reachable shape makes the old
             * wording read as a lie: `for s in self.items` over a
             * List[<protocol>] IS a List expression — it is the element that
             * has no native form. */
            return CG_DECLINE(n, "this for-loop's iterable does not lower "
                                 "natively (range(...) in the header, a "
                                 "List/Set/Dict/str expression of "
                                 "natively-representable elements, a "
                                 "rank-1 Array/Tensor, or a File)");
        }
        return native_block_ok(cg, mod, n->c);
    }
    case VELO_AST_MATCH: {
        /* An int (a char too), float or bool subject (a literal of its kind,
         * or/guard/capture/wildcard), a str subject
         * (literal/or/guard/wildcard, value-compared — gap G7), an enum
         * subject (enum-member literal/or/guard/wildcard), a List[int]
         * subject (sequence/wildcard/whole capture), a Dict[str,int] subject
         * (mapping/wildcard/whole capture; a tuple takes one too), an `any` or
         * PROTOCOL subject (struct patterns dispatch on the tag), or a CONCRETE
         * STRUCT subject (XG1: no tag — the NULL guard alone, plus the
         * same-struct discriminator below). A `T | None` subject is admitted by
         * its PAYLOAD's ctype: its unwrapping arms are that payload's arms
         * behind a presence test, and `case None:`, `_` and a capture of the
         * whole optional test nothing else. */
        cg_ctype_t st = ctype_of(n->a);
        const struct velo_lang_type *opt_payload = NULL;
        bool opt = cg_match_opt_subject(n->a, &opt_payload, &st);
        bool scalar_subj = st == CT_INT || st == CT_FLOAT || st == CT_BOOL;
        if (!scalar_subj && st != CT_STRING && st != CT_ENUM &&
            st != CT_LIST_I64 && st != CT_TUPLE &&
            !native_dict_subject(n->a, st) && st != CT_SUM &&
            st != CT_PROTOCOL &&
            st != CT_ERRUNION &&
            st != CT_STRUCT /* a concrete-struct subject (XG1); a parking
                               arm rides the goto machine,
                               cg_goto_match_subject_ok */) {
            return CG_DECLINE(n, "a `match` on a scrutinee of this type does "
                                 "not lower natively");
        }
        /* SPLIT FROM THE TYPE TEST ON PURPOSE: a supported type with an
         * unsupported EXPRESSION (`match [x.v for x in b]:` over List[int])
         * reported "scrutinee of this type", sending the reader after a
         * type-support gap that does not exist. */
        /* THE SUBJECT EXPRESSION. A parking `tls` operation, a socket-park
         * builtin (node_is_socket_park), or a channel `recv` is
         * admitted here even though native_expr_ok refuses all three (none
         * has a plain C symbol): the async match machine HOISTS such a
         * subject into the match's own temp through emit_async_tls_park_into
         * / emit_async_socket_park_any_into / emit_async_recv_park_into, the
         * same emitters the `x = <op>(...)`
         * binding goes through. match_subject_park_hoist_ok is the ONE
         * predicate for all three (and for the socket/recv
         * pair) — and it runs each kind's
         * own LET/ASSIGN argument-shape rule (tls_park_bind_ok /
         * socket_park_bind_ok / recv_call_ok), not merely a name/kind test:
         * admitting the bare CALL SHAPE here let a park-bearing ARGUMENT
         * (`match sock_read(c, slow(16)):`, `slow` itself parking) emit an
         * implicit-declaration call the gate never re-checked, and let a
         * non-IDENT, side-effecting channel expression
         * (`match recv(pick(ch)):`) reach an emitter that evaluates it up to
         * three times — a silent native/VM divergence, not a decline. A SYNC
         * CALL to a parking velo task is admitted here for the identical
         * "no plain C symbol" reason: the same machine hoists
         * it through the LET form's own spawn + await — see
         * hoisted_async_call_ok (which extends to a
         * bare discarded statement, its own separate EXPR_STMT arm further
         * down); it already runs its own full argument fence. This SYNC arm is
         * consulted for a park-bearing match too (native_async_match_ok's own
         * BELT comment records the empirical order), so both exemptions have to
         * stand in both gates or the hook that fires first declines the shape
         * the other admits. */
        if (!match_subject_park_hoist_ok(cg, mod, n->a) &&
            !hoisted_async_call_ok(cg, mod, n) &&
            !native_expr_ok(cg, mod, n->a)) {
            return CG_DECLINE(n, "this `match` scrutinee EXPRESSION does not "
                                 "lower natively");
        }
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            bool pat_ok =
                opt && (cg_opt_arm_takes_whole(arm->a) ||
                        velo_ast_pattern_is_none(arm->a))
                    ? true
                : scalar_subj ? native_scalar_pattern_ok(cg, mod, arm->a, st)
                : st == CT_STRING   ? native_str_pattern_ok(cg, mod, arm->a)
                : st == CT_ENUM     ? native_enum_pattern_ok(cg, mod, arm->a)
                : st == CT_LIST_I64 ? native_list_pattern_ok(cg, mod, arm->a)
                : st == CT_TUPLE    ? native_tuple_pattern_ok(cg, mod, arm->a)
                : st == CT_ERRUNION
                    ? native_eu_pattern_ok(
                          cg, mod, arm->a,
                          n->a->rtype != NULL ? n->a->rtype->sdecl : NULL)
                : native_dict_subject(n->a, st)
                    ? native_dict_pattern_ok(cg, mod, arm->a, n->a)
                    /* CT_SUM, CT_PROTOCOL and CT_STRUCT share the pattern gate:
                     * the admitted set (wildcard; a `None` literal, tested
                     * against a NULL object; a bare capture by the
                     * blocks below; struct pattern with
                     * any-type captures, int/enum literals, nested struct
                     * patterns) is identical — only the ARM TEST differs
                     * (tag+NULL vs NULL alone), which is the emitters' split,
                     * not the gate's. */
                    : native_any_pattern_ok(cg, mod, arm->a);
            /* a dead literal arm of a monomorphized clone (a
             * `case 1:` over `T = List[int]`) lowers to NOTHING -- the
             * emitter skips it (native_match_arm_dead) -- so the per-kind
             * pattern gate above, which knows no such shape, is moot. */
            if (native_match_arm_dead(arm)) {
                pat_ok = true;
            }
            /* A BARE CAPTURE on a sum / protocol subject binds
             * the WHOLE velo_cgproto cell. The checker stamps the capture
             * with the subject's own type (check_pattern, PAT_CAPTURE), so
             * the ctype test below is a SAFETY CHECK, unreachable today: if
             * the checker ever narrowed a capture to a bare struct, binding
             * the cell to that local would be a C type error, so it declines
             * instead. A CT_STRUCT subject's capture is the next rule. */
            if (!pat_ok && arm->a != NULL && arm->a->kind == VELO_AST_PATTERN &&
                arm->a->aux == VELO_AST_PAT_CAPTURE &&
                (st == CT_SUM || st == CT_PROTOCOL)) {
                pat_ok = arm->a->rtype != NULL &&
                         ctype_of_type(tsubst_resolve(arm->a->rtype)) == st;
            }
            /* A bare capture (`case it:`) or a REFINEMENT capture
             * (`case Good as g:`, which the checker made a bare capture plus
             * a spliced guard) on a concrete struct subject: typed at the
             * subject's own struct, so the emitter's capture arm binds the
             * pointer whole, None included. */
            if (!pat_ok && st == CT_STRUCT) {
                pat_ok = cg_struct_capture_ok(n->a, arm->a);
            }
            /* THE CONCRETE-SUBJECT DISCRIMINATOR (XG1 review Blocker):
             * for CT_SUM the TAG TEST is what makes a mismatched struct
             * pattern safe at runtime; a CT_STRUCT arm has no tag, so a
             * pattern naming a DIFFERENT struct than the subject's would
             * match any non-NULL subject while the VM matches no such arm
             * (measured: native 1 vs VM 2 — a silent divergence) — or
             * emit uncompilable C when the field names differ. Such an
             * arm can never match; decline it by sdecl identity. In concrete
             * code the checker rejects it first (check_pattern);
             * the row is reachable only from a GENERIC clone (`match v:` over
             * a `T`, checked once per instantiation), where the arm is live
             * for another instantiation and so cannot be a checker error.
             * The checker folds a top-level dead arm out of
             * the clone, so three routes reach it: a dead arm whose
             * pattern names a generic struct; a match in which every arm is
             * dead; a nested or or-pattern dead arm. */
            if (pat_ok && st == CT_STRUCT &&
                !cg_struct_arm_names_subject(cg, mod, n->a, arm->a)) {
                return CG_DECLINE(arm,
                                  "this `match` arm's struct pattern names a "
                                  "different struct than the subject's type — "
                                  "it can never match");
            }
            if (!pat_ok) {
                /* A per-kind pattern gate may name its own reason first; this
                 * arm names the family, and is the only name a gate that
                 * stays silent gets. */
                return CG_DECLINE(arm, "a `match` pattern in this arm does not "
                                       "lower natively");
            }
            if (arm->b != NULL && ctype_of(arm->b) != CT_BOOL) {
                /* Checker twin: typecheck_expr.c:311 require_bool_cond. */
                return CG_CHECKER_BELT(arm, "a `match` arm guard is not a "
                                            "bool (checker: "
                                            "require_bool_cond)");
            }
            if (arm->b != NULL && !native_expr_ok(cg, mod, arm->b)) {
                return CG_DECLINE(arm, "a `match` arm guard must be a native "
                                       "bool expression");
            }
            if (!native_block_ok(cg, mod, arm->c)) {
                /* NO DECLINE HERE ON PURPOSE: native_block_ok already reported
                 * the failing statement and its line. Naming the rule again at
                 * every enclosing scope is what makes a trace noise. */
                return false;
            }
        }
        return true;
    }
    case VELO_AST_SLEEP:
        /* `time.sleep(<duration>)` — a timer park point (only in an async
         * task, which lowers to a state machine). The duration is a native
         * int (ms). */
        return n->a != NULL && ctype_of(n->a) == CT_INT &&
               native_expr_ok(cg, mod, n->a);
    case VELO_AST_WITH:
        /* `with Domain() as d:` — a nursery scope (only VELO_AST_WITH left
         * after the file-`with` desugars to a BLOCK). Its body is spawns; the
         * owner parks on the join. */
        return native_domain_ok(cg, mod, n);
    case VELO_AST_SELECT:
        /* a FUTURELESS select (a `readable` arm, maybe a
         * `timeout`) parks on its socket and its own deadline, so it needs no
         * Domain and stands anywhere an async task's statement can — lowered
         * by the async walker's one SELECT arm (lower_native_select). A
         * select over futures is a Domain-body statement only
         * (domain_branch_ok's CG_STMT_SELECT arm); here it keeps the
         * refusal it always had. */
        if (!select_is_futureless(n)) {
            return CG_DECLINE(n, "a `select` over futures lowers only inside "
                                 "a `with Domain()` body");
        }
        return native_select_ok(cg, mod, n, /*in_domain=*/false);
    case VELO_AST_EXPR_STMT: {
        /* A bulk call whose source is a comprehension: built into a temp
         * first, the call then reads the temp. */
        const velo_ast_node_t *hc = stmt_hoisted_comp_src(cg, mod, n);
        if (hc != NULL) {
            bool handled = false;
            return native_bulk_call_ok(cg, mod, n->a, hc, &handled);
        }
    }
        /* A bare `spawn <call> inside d` statement (future discarded). */
        if (n->a != NULL && n->a->kind == VELO_AST_SPAWN) {
            return native_spawn_ok(cg, mod, n->a);
        }
        /* GIR1: a BARE `-> None` complex-extern call — the mainloop shape
         * (g_main_loop_run). Dispatch + await-discard; the async walkers
         * carry the emitter arm in this same commit (the fence rule). The
         * ARGS still gate as expressions; the callee's signature was
         * vetted inside the predicate. */
        if (stmt_is_complex_none_call(cg, mod, n) && n->a != NULL) {
            /* The predicate already implies n->a != NULL; the repeated
             * test is for the analyzer, which cannot see through it. */
            for (size_t i = 0; i < n->a->items.count; i++) {
                if (!native_expr_ok(cg, mod, n->a->items.items[i])) {
                    return CG_DECLINE(n, "a complex-call argument does not "
                                         "lower natively");
                }
            }
            return true;
        }
        /* a bare `f(...)` statement calling a PARKING velo task
         * — the result thrown away, hoisted the same way a
         * `match` subject is hoisted: no plain C symbol exists to call
         * (native_expr_ok's own callee test refuses it below), so the async
         * walkers spawn + await into an anonymous temp instead
         * (emit_async_discard_call, codegen_async_await.c).
         * hoisted_async_call_ok already vets every arg
         * (async_call_inputs_alias_free, inside call_to_async_ok_ex) and — ONLY
         * at this position — admits a
         * `-> None` callee too, since there is no destination the result
         * needs to fill. */
        if (hoisted_async_call_ok(cg, mod, n)) {
            return true;
        }
        /* a bare `f(...) !` statement — a TRYPROP ROOT whose ok
         * value is discarded, exactly the LET/ASSIGN/RETURN roots' own
         * shape (native_tryprop_root_ok), just with nothing to bind it to.
         * Reusing that ONE predicate (rather than re-deriving admission
         * here) is what keeps a discarded root from ever admitting a shape
         * a bound one refuses — it already carries the sync-call-to-async
         * split, so a bare `!` over a PARKING callee composes
         * for free: `g()!` where g is effectively async is judged the same
         * way `x = g()!` is, and stmt_is_async_call_root
         * (codegen_classify_await.c) makes the enclosing task's
         * owner-shape/park-count classification agree.
         */
        if (n->a != NULL && n->a->kind == VELO_AST_TRYPROP) {
            return native_tryprop_discard_ok(cg, mod, n->a);
        }
        /* A bare `sock_send(c, msg)`: its None result binds nothing, so
         * ph_stmt keeps it at the root and it lowers as
         * CG_STMT_SOCKET_PARK_BIND; the operands' shape rule is the binding
         * form's. */
        if (n->a != NULL && node_is_sock_send_call(n->a)) {
            return sock_send_stmt_ok(cg, mod, n->a);
        }
        /* A print statement lifts each string arg to a temp (single-eval), so
         * it accepts any string expression — including print(fn()) returning
         * str. */
        if (call_is_print(cg, mod, n->a)) {
            /* `print(m, f(x) !)` -- the `!` is hoisted ahead of
             * the statement (stmt_nested_tryprop); every argument must still
             * render. */
            if (n->a != NULL && stmt_nested_tryprop(cg, mod, n) != NULL) {
                const velo_ast_node_t *th[CG_MAX_COMP_HOISTS];
                if (cg_comp_hoists(
                        (const velo_ast_node_t *const *)n->a->items.items,
                        n->a->items.count, th) != 0) {
                    return CG_DECLINE(n, "a print() holding both a nested `!` "
                                         "and a comprehension");
                }
                for (size_t i = 0; i < n->a->items.count; i++) {
                    const velo_ast_node_t *pa = n->a->items.items[i];
                    if (!render_type_ok(cg, ctype_of(pa), pa->rtype, pa)) {
                        return false;
                    }
                }
                return true;
            }
            /* A comprehension argument is built into a temp ahead of the
             * print (lower_native_stmt), which reads it. */
            const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
            int nh =
                n->a != NULL
                    ? cg_comp_hoists(
                          (const velo_ast_node_t *const *)n->a->items.items,
                          n->a->items.count, hs)
                    : 0;
            if (nh < 0) {
                return CG_DECLINE(n, "a comprehension in this print() cannot "
                                     "be built ahead of the arguments before "
                                     "it");
            }
            if (!cg_comp_hoists_ok(cg, mod, hs, nh)) {
                return false;
            }
            int mark = cg_gate_comp_hoists_push(hs, nh);
            bool ok = print_args_ok(cg, mod, n->a);
            cg_gate_comp_hoists_pop(mark);
            return ok;
        }
        /* `set_priority(band)` lowers to velo_task_set_priority(velo__self, …).
         * Only the BAND is gated here; that the enclosing task actually HAS a
         * `velo__self` is a whole-task property, checked once in
         * task_inst_is_native_impl (a statement gate has no task in scope). */
        /* The `n->a != NULL` looks redundant — call_is_set_priority is
         * NULL-safe — but it is not: that function lives in another TU, so
         * clang-analyzer cannot see the guarantee and reports a null deref on
         * the items read below. A review flagged this check as redundant; the
         * tidy gate then rejected removing it. */
        if (n->a != NULL && call_is_set_priority(cg, mod, n->a)) {
            if (n->a->items.count != 1) {
                /* A belt: call_is_set_priority excludes a user
                 * task and a struct constructor, so only the builtin
                 * reaches here and the checker hard-errors on its arity. */
                return CG_CHECKER_BELT(n->a, "set_priority takes one band");
            }
            return native_expr_ok(cg, mod, n->a->items.items[0]);
        }
        /* A by-reference `send(ch, v)`: statements only (region + envelope). */
        /* a reply (any payload) and a discarded ask are
         * vetted BEFORE the by-ref send arm, whose predicate a by-ref reply
         * or ask also satisfies (node_is_chan_byref_send keys on the
         * payload, not the verb). */
        if (stmt_is_chan_reply(n)) {
            return chan_reply_ok(cg, mod, n->a);
        }
        if (stmt_is_recv_discard(n) && node_is_chan_ask(n->a)) {
            return recv_discard_ok(cg, mod, n);
        }
        if (n->a != NULL && node_is_chan_byref_send(n->a)) {
            return chan_byref_send_ok(cg, mod, n->a);
        }
        /* A bare, DISCARDED `recv(ch)` statement — admitted
         * here (rather than only by name in domain_branch_ok /
         * async_branch_ok) because THIS arm is what native_block_ok's plain
         * top-level walk of task->b goes through with no special dispatch
         * of its own; without it, a task whose only async construct is a
         * top-level discarded recv failed `native_block_ok` outright, before
         * the async top_level_park classification in
         * task_inst_is_native_impl (codegen_native.c) ever ran. native_expr_ok
         * has no arm for a bare recv call — every OTHER recv admission binds it
         * first — so this must be its own EXPR_STMT arm rather than falling
         * to the generic `native_expr_ok(n->a)` below, which declines it. */
        if (stmt_is_recv_discard(n)) {
            return recv_discard_ok(cg, mod, n);
        }
        return native_expr_ok(cg, mod, n->a);
    /* An arm that lowers to nothing is still written out: "does nothing" is
     * not the same as "needs no code" (CLAUDE.md). */
    // NOLINTNEXTLINE(bugprone-branch-clone)
    case VELO_AST_PASS:
        return true; /* nothing to lower: it does nothing */
    case VELO_AST_DEL: {
        /* `del d[k]` (lower_native_del): a native str-, int- or struct-keyed
         * Dict and a key the dict's helpers take, as `d[k]` reads. */
        const velo_ast_node_t *t = n->a;
        if (t == NULL || t->kind != VELO_AST_INDEX) {
            return CG_CHECKER_BELT(n, "`del` takes a `d[k]` target "
                                      "(checker: check_del)");
        }
        cg_ctype_t dct = ctype_of(t->a);
        if (dct == CT_SHARED) {
            return cg_shared_stmt_ok(cg, mod, n);
        }
        if (dct != CT_DICT_SI && dct != CT_DICT_II && dct != CT_DICT_STRUCT) {
            return CG_DECLINE(n, "`del` on this Dict type does not lower "
                                 "natively");
        }
        return ct_dict_key_ok(dct, keyed_arg_ctype(t->a, t->b)) &&
               native_expr_ok(cg, mod, t->a) && native_expr_ok(cg, mod, t->b);
    }
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
        /* Both native paths lower every admissible named target: the
         * ASYNC path through the async walker's loop_ctx_t chains
         * (mirroring the VM's own per-frame `co->loops[]`, compiler.c), the
         * SYNC path through a per-loop chain (sync_loop_ctx) -- an UNNAMED or
         * SAME-LEVEL-named target lowers to the literal C
         * `break;`/`continue;`, and only a genuinely multi-level jump
         * synthesizes a `goto` to a lazily-computed label. So this arm is
         * unconditional.
         *
         * A coop-crossing target is not special HERE either — the async
         * walker lowers it and charges the crossed coop loops on the jump
         * (lower_coop_crossing_charge), and a coop loop can only ever be async
         * (a `flag`- marked FOR/WHILE forces task_is_async_eff —
         * node_has_async_impl — so this arm never even sees one on a genuinely
         * sync task). A GENERATOR step fn's own body walk
         * (native_gen_body_ok_r) does NOT fall through to this arm at all for a
         * break/continue — see its own BREAK/CONTINUE arm for why it declines
         * unconditionally instead (that decline is permanent: generator loops
         * stay out of named-loop scope entirely). */
        return true;
    case VELO_AST_BLOCK:
        /* A nested statement block — the `with <resource> as f:` desugar
         * (a LET + a block DEFER: close). Locals are function-scoped, so it
         * just runs its statements in order. */
        return native_block_ok(cg, mod, n);
    /* RAISE heads a run of decline arms sharing `return false` by
     * coincidence — each comment documents its own reason (the deleted
     * TRY arm once broke this run). */
    // NOLINTNEXTLINE(bugprone-branch-clone)
    case VELO_AST_RAISE:
        /* A parse error since the removal (errors are values): parser.c:4044,
         * and typecheck_stmt.c:3278. Only a synthetic tree could carry one; a
         * belt (Debug asserts, Release declines). */
        return CG_CHECKER_BELT(n, "`raise` was removed; errors are values "
                                  "(checker: parser)");
    case VELO_AST_META_IF:
        /* `@if` is COMPILE-TIME: the type check folds it and splices the live
         * arm into the enclosing block, so this backend never sees one — it can
         * only arrive on a compile that skipped the checker. The GATE says no,
         * which is what keeps the emitter (which has no lowering for it) from
         * ever being handed one. Gate and emitter agreeing is the whole rule
         * here; a gate that let this through would be a segfault, not an error.
         */
        return CG_CHECKER_BELT(n, "`@if` is compile-time and never reaches a "
                                  "backend (checker: the meta fold)");
    case VELO_AST_META_FOR:
        /* `@for` is COMPILE-TIME too: the type check unrolls it and splices the
         * per-field bodies into the enclosing block, so this backend never sees
         * one. Same rule as `@if` — the gate rejecting it is what keeps the
         * emitter from a node it has no lowering for. */
        return CG_CHECKER_BELT(n, "`@for` is compile-time and never reaches "
                                  "a backend (checker: the meta fold)");
    case VELO_AST_META_QUOTE:
        /* A macro's quotation (docs/macros-design.md) is COMPILE-TIME too:
         * the type check's macro expander clones/renames/splices it away
         * before either backend runs. Same rule as `@if`/`@for`. */
        return CG_CHECKER_BELT(n, "`@quote` is compile-time and never "
                                  "reaches a backend (checker: the macro "
                                  "expander)");
    case VELO_AST_TRANSACTION:
        /* `with d.transaction():` (lower_shared_txn): the collection, then
         * the body as any block; the checker leaves nothing in it that
         * parks, yields or leaves it but `!` / `fail` / a fault (so the park
         * hoist, ph_stmt, needs no arm for it). */
        return native_expr_ok(cg, mod, n->a) && native_block_ok(cg, mod, n->b);
    default:
        /* An unhandled statement KIND, as opposed to an unsupported shape of a
         * handled one. Worth telling apart in the trace: this is the arm a
         * newly added construct lands on before anyone teaches the backend
         * about it, and "this kind has no native lowering" points at the gate,
         * where the earlier arms point at the program. */
        return CG_DECLINE(n, "this statement kind has no native lowering");
    }
}

const velo_ast_node_t *
stmt_hoisted_comp_src(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    const velo_ast_node_t *call =
        st != NULL && st->kind == VELO_AST_EXPR_STMT ? st->a : NULL;
    if (call == NULL || call->items.count != 2 ||
        !(call_is(call, VELO_AST_CALL_BUILTIN_LIST_EXTEND) ||
          call_is(call, VELO_AST_CALL_BUILTIN_SET_BULK) ||
          call_is(call, VELO_AST_CALL_BUILTIN_DICT_BULK) ||
          call_is(call, VELO_AST_CALL_BUILTIN_SHARED_BULK))) {
        return NULL;
    }
    const velo_ast_node_t *comp = call->items.items[1];
    if (comp->kind != VELO_AST_COMPREHENSION &&
        cg_comp_of(comp, NULL) == NULL) {
        return NULL;
    }
    cg_ctype_t ct = ctype_of(comp);
    return ct_is_native(ct) && ct == comp_target_ctype(comp) &&
                   native_comprehension_ok(cg, mod, comp)
               ? comp
               : NULL;
}

bool
native_block_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *block)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return CG_DECLINE(block, "not a block");
    }
    for (size_t i = 0; i < block->items.count; i++) {
        if (!native_stmt_ok(cg, mod, block->items.items[i])) {
            /* The ONE site that turns "some statement in this task" into a
             * place to jump to. The statement-level gates below (native_stmt_ok
             * and the expression gates it calls) are not individually
             * instrumented — there are hundreds — so this reports the failing
             * statement's SOURCE LINE, which is enough to read the construct
             * and find the arm that refused it. A gate that answers "which
             * declaration" but not "which line" was measured as the remaining
             * gap after the first pass. */
            return CG_DECLINE(block->items.items[i],
                              "this statement does not lower natively");
        }
    }
    return true;
}

/* ============== Native lazy generators: the step-walker gate ==============
 *
 * A `for v in g(...)` whose callee is a bodied, non-generic generator the
 * call BINDS to is a LAZY site: it lowers through the emitted
 * velo_gen_<g>___I___step machine instead of collecting a list first. The
 * callee may be written flat (`g(...)`), MODULE-DOTTED (`m.g(...)`) or as a
 * CONCRETE-receiver method (`obj.m(...)`), and the arguments bind exactly as
 * an ordinary call's do — positionally, by keyword, or from a parameter's
 * default. The lazy-set contract is shared with the VM's for_iter_gen_fn
 * (compiler.c) — the two backends must classify identically or the
 * observable interleaving would differ per backend. What stays EAGER on
 * BOTH: a shadowed callee, a PROTOCOL or generic receiver (dispatch nature,
 * not residue), and a `*args`/`**kwargs` callee (the step struct holds one
 * member per declared parameter and the pull site has no list/dict to build
 * into it).
 *
 * The STEP WALKER lowers a bounded construct set — straight-line native
 * statements, if/elif/else, while, for-over-range, for-over-generator
 * (delegation, recursion included), yield, bare return. A yield buried in
 * anything else (match/try/with-file/indexed-for) DECLINES the program (box
 * to the VM — lazy there too, so semantics stay one thing). Gate and step
 * emitter must agree arm for arm (the codegen_gate.c:6-11 contract). */

/* Any yield beneath @p n — the step walker's routing test, shared with the
 * step EMITTER (codegen_async_gen.c) so the two route identically. */
static velo_ast_visit_t
gen_subtree_has_yield_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_YIELD) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
gen_subtree_has_yield(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, gen_subtree_has_yield_visit, NULL);
}

/* Does @p pat, an arm's pattern over a FALLIBLE subject whose error decl is
 * @p errdecl (the single error struct, or the synthesized sum), name one of
 * the error variants, or is it an or of such (the checker admits an or of
 * only error variants or only ok values)? Read by native_eu_pattern_ok and by
 * the park hoist's match split (codegen_park_hoist.c ph_match_split), which
 * must agree on which arms are the error family. */
bool
cg_eu_pattern_names_error(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *pat,
                          const velo_ast_node_t *errdecl)
{
    if (pat != NULL && pat->kind == VELO_AST_PATTERN &&
        pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            if (!cg_eu_pattern_names_error(cg, mod, pat->items.items[i],
                                           errdecl)) {
                return false;
            }
        }
        return pat->items.count > 0;
    }
    if (pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pat->aux != VELO_AST_PAT_STRUCT || errdecl == NULL) {
        return false;
    }
    /* Resolve the arm's pattern to its real struct decl rather
     * than comparing `pat`'s literal spelling against the variant's text:
     * the checker already recorded this on every PAT_STRUCT node
     * (check_pattern -> record_resolved_decl), so pattern_struct_decl reads
     * it back instead of re-deriving a scope answer — which would silently
     * fail for an alias-imported variant name (`case Alpha(msg):` where
     * 'Alpha' is `from errs import EA as Alpha` spells neither 'EA' nor
     * anything byte-equal to it). Comparing by DECL identity below is then
     * correct regardless of how the pattern was spelled (alias, dotted, or
     * direct) — each sum variant ident carries the struct decl the checker
     * minted it from (resolved_decl, stamped at errunion_sum_decl's mint on
     * every check), so no name is looked up at all. */
    const velo_ast_node_t *pdecl = pattern_struct_decl(cg, mod, pat);
    bool in_set = false;
    if (pdecl != NULL) {
        if (errdecl->kind == VELO_AST_SUM_DECL) {
            for (size_t i = 0; i < errdecl->items.count; i++) {
                const velo_ast_node_t *v = errdecl->items.items[i];
                /* Stamped at the mint on every check (see above); a NULL
                 * would silently read as "not in the set". */
                assert(v->resolved_decl != NULL);
                if (v->resolved_decl == pdecl) {
                    in_set = true;
                    break;
                }
            }
        } else {
            in_set = pdecl == errdecl;
        }
    }
    return in_set;
}

/* A pattern arm over a FALLIBLE (`T ! E`) subject: an ERROR-VARIANT struct
 * pattern rides the cgproto machinery (native_any_pattern_ok); a capture /
 * wildcard binds the OK half (its nativeness is the subject's, already
 * gated). A struct pattern that is NOT an error variant (an ok-STRUCT arm)
 * declines — the emitter's struct arms all test the ERROR tag, so lowering
 * one would make it dead code while the VM matched it (a silent
 * divergence). A literal arm stays declined. @p errdecl is the
 * subject's error decl (the single error struct, or the synthesized sum). */
bool
native_eu_pattern_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                     const velo_ast_node_t *errdecl)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE && expr_is_none_typed(pat)) {
        /* the ok half of a `None ! E` subject binds None, and a
         * None local does not lower (eu_ok_is_none's census); `case _:`
         * is the spelling that lowers. */
        return CG_DECLINE(pat, "a capture arm binds the None ok half of a "
                               "`None ! E` subject; a None local does not "
                               "lower natively (use `case _:`)");
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE || pat->aux == VELO_AST_PAT_WILDCARD) {
        return true;
    }
    if (pat->aux == VELO_AST_PAT_OR) {
        /* an or of error variants: each alternative is one */
        for (size_t i = 0; i < pat->items.count; i++) {
            if (pat->items.items[i]->aux != VELO_AST_PAT_STRUCT) {
                return CG_DECLINE(pat, "an or-pattern over a fallible subject "
                                       "lowers only as an or of error "
                                       "variants");
            }
            if (!native_eu_pattern_ok(cg, mod, pat->items.items[i], errdecl)) {
                return false;
            }
        }
        return pat->items.count > 0;
    }
    if (pat->aux != VELO_AST_PAT_STRUCT || errdecl == NULL) {
        return false;
    }
    if (!cg_eu_pattern_names_error(cg, mod, pat, errdecl) ||
        !native_any_pattern_ok(cg, mod, pat)) {
        return false;
    }
    /* A literal FIELD sub-pattern (`case IoError(0, m)`) is admitted by the
     * any-gate but NEITHER eu arm emitter (sync lower_eu_match_arm, async
     * emit_async_eu_arm_test) tests it — the arm would match EVERY instance
     * of the variant (VM 2 / native 1, measured). Decline until the
     * emitters gain the literal conjunct lower_any_match_arm has. */
    for (size_t i = 0; i < pat->items.count; i++) {
        if (pat->items.items[i]->aux != VELO_AST_PAT_CAPTURE &&
            pat->items.items[i]->aux != VELO_AST_PAT_WILDCARD) {
            return false;
        }
    }
    return true;
}

/* The RECEIVER expression of a METHOD-form lazy pull `obj.m(...)`, or NULL
 * for the FLAT (`g(...)`) and MODULE-DOTTED (`m.g(...)`) forms.
 *
 * A NAMED PREDICATE because four sites read it and they must agree by
 * construction: the two gates (native_gen_for_ok and
 * native_gen_body_ok_r's delegation arm) and the two emitters
 * (lower_native_for in codegen.c, emit_gen_branch's delegation arm in
 * codegen_async_gen.c). A module-dotted callee is an ATTR too, so the
 * `->a->kind == VELO_AST_ATTR ? 1 : 0` test would bind
 * the MODULE NAME as self and read one parameter past the end (a segfault
 * once the module-dotted shape is admitted). The module-member tag is what
 * tells them apart. */
const velo_ast_node_t *
cg_gen_lazy_recv(const velo_ast_node_t *call)
{
    return call != NULL && call->a != NULL && call->a->kind == VELO_AST_ATTR &&
                   call->a->aux != VELO_AST_ATTR_MODULE_MEMBER
               ? call->a->a
               : NULL;
}

/* Bind a lazy pull's arguments to @p gen's parameters into @p res — keyword
 * arguments matched by name, omitted parameters filled from their defaults —
 * exactly as an ordinary call binds, `res.fixed` staying DECL-INDEXED from
 * the first parameter after self.
 *
 * False when the bind fails, or when the callee takes `*args`/`**kwargs`:
 * the step struct holds one member per declared parameter and the pull site
 * has no list/dict to build into it. That shape would emit `velo__gsi0.xs = 7`
 * against a `velo_list_i64 *` member — uncompilable C — if an arity test
 * (`items.count == decl->items.count`) admitted a one-argument call to a
 * one-`*args`-parameter generator.
 *
 * The native binder for the lazy set. The CLASSIFIER is escape.c's
 * velo_lang_iter_lazy_pull_lowered, which binds through
 * velo_ast_bind_call with the same bound and failure test as here — the two
 * must agree, since a pull it admits and this rejects would decline at a
 * gate or fail in an emitter. Both gates and both emitters walk this
 * rebinding's `res.fixed`, so no site indexes the WRITTEN argument list in
 * parallel with the parameter list again — the shape that left an omitted
 * default's member at `{0}` (a silent wrong answer, not a compile error) and
 * that handed a VELO_AST_KWARG node to native_expr_ok (an over-decline). */
bool
cg_gen_lazy_bind(const velo_ast_node_t *call, const velo_ast_node_t *gen,
                 velo_bind_result_t *res)
{
    char errbuf[128];
    const velo_ast_node_t *at = NULL;
    size_t self_off = cg_gen_lazy_recv(call) != NULL ? 1u : 0u;
    if (gen->items.count < self_off ||
        velo_ast_bind_call(call, gen, self_off, VELO_LANG_MAX_ARGS, res, errbuf,
                           sizeof errbuf, &at) < 0) {
        return false;
    }
    return res->vararg_param == NULL && res->kwargs_param == NULL;
}

/* Contract in codegen_gate_internal.h. */
bool
cg_gen_is_fallible(const velo_ast_node_t *gen)
{
    return gen != NULL && gen->a != NULL &&
           gen->a->kind == VELO_AST_ERRUNION_TYPE;
}

/* Contract in codegen_gate_internal.h. */
const struct velo_lang_type *
cg_gen_list_type(const velo_ast_node_t *gen)
{
    const struct velo_lang_type *rt = task_ret_type(gen);
    return cg_gen_is_fallible(gen) ? container_elem_type_of(rt) : rt;
}

/* The generator DECL a for-in iterable lazily pulls, or NULL — and, through
 * @p out_call (optional), the CALL node the pull site binds arguments from.
 *
 * THE RULE IS escape.c's: velo_lang_iter_lazy_pull_lowered, the
 * iterable half of velo_lang_for_lazy_pull_lowered — the one the exit plan's
 * GEN_FREE / instance rewind and the VM read. This was a third copy of it
 * (its own by-name callee resolution, receiver test and binding check);
 * now the native pull site, its rewinds and the plan cannot classify one
 * loop two ways. The loop's own `coop` test stays the caller's (the gate
 * declines a coop for over a lazy pull by name).
 *
 * THE OUT-PARAMETER IS THE POINT, and it is the VM's own shape
 * (compiler.c's for_iter_gen_fn, which carries the identical comment): a
 * FALLIBLE pull site is spelled `for x in gen(...)!`, so the iterable is a
 * TRYPROP wrapping the call, and every caller that goes on to bind arguments
 * or fill parameter members needs the UNWRAPPED node. Re-deriving it puts a
 * second copy of the unwrap in another function, and the two disagreeing is
 * not a diagnostic but a crash — the pull site would fill a state struct from
 * one node while the classifier resolved a different one. @p out_call is
 * meaningful ONLY when the return is non-NULL: it is written before the
 * call-shape bail, so a NULL return may leave it pointing at a non-CALL. */
const velo_ast_node_t *
native_gen_lazy_callee(const velo_ast_node_t *it,
                       const velo_ast_node_t **out_call)
{
    if (out_call != NULL) {
        *out_call = it != NULL && it->kind == VELO_AST_TRYPROP ? it->a : it;
    }
    return velo_lang_iter_lazy_pull_lowered(it);
}

/* Every expression a lazy pull site EVALUATES: the method form's receiver,
 * then each bound argument — a written positional, a keyword argument's
 * VALUE, or an omitted parameter's DEFAULT. Shared by native_gen_for_ok and
 * native_gen_body_ok_r's delegation arm, which walked `call->items` directly
 * and so handed a VELO_AST_KWARG node (no lowering) to native_expr_ok and a
 * module-name IDENT (no lowering) to the receiver test. */
static bool
gen_lazy_args_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call,
                 const velo_ast_node_t *gen)
{
    const velo_ast_node_t *recv = cg_gen_lazy_recv(call);
    if (recv != NULL && !native_expr_ok(cg, mod, recv)) {
        return CG_DECLINE(call, "the receiver of this lazy generator pull "
                                "does not lower natively");
    }
    velo_bind_result_t res;
    if (!cg_gen_lazy_bind(call, gen, &res)) {
        /* Unreachable: every caller takes @p gen from native_gen_lazy_callee,
         * whose velo_lang_iter_lazy_pull_lowered (escape.c) binds this same
         * call identically and refuses a `*args`/`**kwargs` generator; the
         * checker bound the call first (typecheck_sig_call.c
         * check_task_sig_call). */
        return CG_CHECKER_BELT(call, "this lazy generator pull's arguments do "
                                     "not bind to the generator's parameters "
                                     "(checker: call binding; classifier: "
                                     "velo_lang_iter_lazy_pull_lowered)");
    }
    size_t self_off = recv != NULL ? 1u : 0u;
    for (int i = 0; i < res.nfixed; i++) {
        if (res.fixed[i] == NULL) {
            continue; /* an @extern OUT slot; a generator has a body, so a
                         belt rather than a live arm */
        }
        /* A DEFAULT is the CALLEE's expression and names the callee's
         * module's types, so it is gated THERE — the same rule the VM's
         * compile_bound_args applies by switching cur_mod. Reader 4: the GATE
         * half of the lazy pull-site binder, through the one predicate its
         * emitter half uses. */
        const velo_ast_node_t *prm = gen->items.items[self_off + (size_t)i];
        uint16_t amod = bound_arg_mod(prm, res.fixed[i], gen, mod);
        if (!native_expr_ok(cg, amod, res.fixed[i])) {
            return CG_DECLINE(call, "an argument of this lazy generator pull "
                                    "does not lower natively");
        }
    }
    return true;
}

/* Cycle guard for delegation: recursive `yield from` makes the body graph
 * cyclic, so the walk carries the decls currently on its path. It bounds the
 * walk's depth-first stack, not every path: a generator already proven is
 * not walked again on a deeper one. */
#define VELO_GEN_GATE_MAX_DEPTH 32

/* One pull site's walk over the delegation graph.
 *
 * Every generator is walked ONCE per pull site: a delegation graph with
 * fan-out 2, cyclic or not, is linear in its generators, not 2^depth.
 * A walk that met a generator already on the path ASSUMED it lowers (the
 * coinductive cycle rule), and a success resting on such an assumption is
 * remembered too. That is sound ONLY because no caller in this walk recovers
 * from a false: a failure returns false out of the whole pull site's walk,
 * and the memo dies with it. A disjunction over these walkers would break
 * the memo. */
struct gen_gate_path {
    const velo_ast_node_t *seen[VELO_GEN_GATE_MAX_DEPTH + 1];
    int nseen;
    const velo_ast_node_t **proven; /* grows; on OOM it stops remembering */
    int nproven;
    int proven_cap;
};

/* Remember @p gen as lowering (best effort: an OOM only walks it again). */
static void
gen_gate_remember(struct gen_gate_path *path, const velo_ast_node_t *gen)
{
    if (path->nproven == path->proven_cap) {
        int cap = path->proven_cap == 0 ? 16 : path->proven_cap * 2;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)path->proven, (size_t)cap * sizeof(*grown));
        if (grown == NULL) {
            return;
        }
        path->proven = grown;
        path->proven_cap = cap;
    }
    path->proven[path->nproven++] = gen;
}

static bool
gen_gate_proven(const struct gen_gate_path *path, const velo_ast_node_t *gen)
{
    for (int k = 0; k < path->nproven; k++) {
        if (path->proven[k] == gen) {
            return true;
        }
    }
    return false;
}

static bool native_gen_body_ok_r(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *block,
                                 struct gen_gate_path *path);

static bool
native_gen_if_ok_r(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   struct gen_gate_path *path)
{
    if (n->kind != VELO_AST_IF) {
        return CG_DECLINE(n, "not an `if` (an `elif`/`else` chain link of "
                             "another kind; belt)");
    }
    if (ctype_of(n->a) != CT_BOOL || !native_expr_ok(cg, mod, n->a)) {
        return CG_DECLINE(n, "this `if` condition does not lower in a "
                             "generator body");
    }
    if (!native_gen_body_ok_r(cg, mod, n->b, path)) {
        return false; /* named by the body walk */
    }
    if (n->c == NULL) {
        return true;
    }
    return n->c->kind == VELO_AST_IF
               ? native_gen_if_ok_r(cg, mod, n->c, path)
               : native_gen_body_ok_r(cg, mod, n->c, path);
}

/* A `match` inside a GENERATOR body whose arms yield — emit_gen_match lowers it
 * as a goto machine in the step fn, exactly as emit_async_match does in a
 * task's.
 *
 * The SUBJECT half is native_async_match_ok's MINUS ITS PARK EXEMPTION, and
 * both halves of that are deliberate: the two emitters share one arm-test
 * emitter (emit_goto_match_arm_test), so admitting a subject or a pattern here
 * that the async gate refuses would hand that shared emitter a shape it has no
 * arm for -- while a PARKING subject, which the async twin now
 * hoists, must stay refused here, because a generator's step fn reserves no
 * resume states and so cannot host a park at all. Hence the bare
 * native_expr_ok below rather than the async twin's exempted form. Of the seven
 * admitted subject ctypes, the GENERATOR cases pin INT, STRING and ERRUNION;
 * LIST/DICT/ENUM ride the shared arm-test emitter and inherit the async
 * twin's pins (review-probed here: all three lower and agree). Only the BODY
 * gate differs — an arm body is generator-valid (native_gen_body_ok_r: yields,
 * nested if/while/for, delegation) rather than async-valid.
 *
 * A break/continue in an arm IS threaded: emit_gen_match
 * walks arms with the enclosing loop context (as emit_async_match does), so a
 * match carrying one routes here even when it yields nothing
 * (native_gen_body_ok_r's MATCH arm).
 *
 * The capture-consistency term at the end is a BELT for the same reason it is
 * one in the async twin, and MEASURED to be: a generator body must lower BOTH
 * ways (the eager collect as well as the lazy step), so the sync MATCH gate
 * walks the same node and its own consistency hook refuses first — lifting
 * this term alone left the colliding-capture program declining, named by
 * native_stmt_ok's hook. Kept so the gate stands on its own if that ever
 * ceases to be true; two arms capturing one name at different ctypes cannot
 * both live in the one C variable per name. */
static bool
native_gen_match_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    struct gen_gate_path *path)
{
    if (n->kind != VELO_AST_MATCH) {
        return CG_DECLINE(n, "not a `match` (belt)");
    }
    if (!native_expr_ok(cg, mod, n->a)) {
        return CG_DECLINE(n, "this match subject expression does not lower "
                             "in a generator body");
    }
    if (!cg_goto_match_subject_ok(cg_match_subject_ctype(n->a))) {
        return CG_DECLINE(n, "this match subject type does not lower in a "
                             "generator body");
    }
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *arm = n->items.items[i];
        if (!cg_goto_match_arm_ok(cg, mod, n, arm)) {
            return CG_DECLINE(arm, "this match pattern does not lower in a "
                                   "generator body");
        }
        if (arm->b != NULL &&
            (ctype_of(arm->b) != CT_BOOL || !native_expr_ok(cg, mod, arm->b))) {
            return CG_DECLINE(arm, "this match guard does not lower in a "
                                   "generator body");
        }
        if (!native_gen_body_ok_r(cg, mod, arm->c, path)) {
            return false; /* named by the body walk */
        }
    }
    return true;
}

/* The generator FRAME gate the step struct
 * keeps one member per (name, identity), so only the frame's own residue
 * declines (cg_frame_local_ok: too many identities for one name, or a read
 * whose stamp names none), and one per yield-bearing loop site, up to
 * cg_gen_sites_fit's cap. Raised under @p gen's decline scope by both
 * callers (native_gen_for_ok and the `yield from` delegation arm of
 * native_gen_body_ok_r), so every lazily-driven generator body is gated
 * once. */
static bool
native_gen_frame_ok(const cg_t *cg, const velo_ast_node_t *gen)
{
    if (!cg_gen_sites_fit(gen)) {
        return CG_DECLINE(gen, "this generator has more yield-bearing loop "
                               "sites than its step struct holds "
                               "(VELO_GEN_MAX_DSITES)");
    }
    local_set_t names = {0};
    for (size_t i = 0; i < gen->items.count; i++) {
        local_add(&names, gen->items.items[i]->text,
                  gen->items.items[i]->text_len);
    }
    collect_locals(cg, gen->mod_id, gen->b, &names);
    bool ok = true;
    for (size_t i = 0; i < names.count && ok; i++) {
        ok =
            cg_frame_local_ok(cg, gen->mod_id, gen, /*gen=*/true,
                              names.names[i], (uint32_t)strlen(names.names[i]));
    }
    local_set_free(&names);
    return ok; /* cg_frame_local_ok named the reason */
}

static bool
native_gen_body_ok_r(const cg_t *cg, uint16_t mod, const velo_ast_node_t *block,
                     struct gen_gate_path *path)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return CG_DECLINE(block, "not a block");
    }
    for (size_t i = 0; i < block->items.count; i++) {
        const velo_ast_node_t *st = block->items.items[i];
        if (st->kind == VELO_AST_YIELD) {
            if (!native_expr_ok(cg, mod, st->a)) {
                return CG_DECLINE(st, "this yielded expression does not "
                                      "lower natively");
            }
            continue;
        }
        if (st->kind == VELO_AST_RETURN) {
            if (st->a != NULL) {
                /* Checker twin: parser.c:2597 ("a generator returns
                 * its yields; use a bare return"). The parser does not see
                 * macro-expanded code, but an expansion arrives as a nested
                 * BLOCK, which native_stmt_ok declines before this walk. */
                return CG_CHECKER_BELT(st, "a valued `return` in a generator "
                                           "body (checker: generator "
                                           "return)");
            }
            continue; /* bare return = exhaustion (return false) */
        }
        /* a labelled jump leaving a YIELD-FREE
         * statement through a loop nested in it targets a yield-bearing
         * step loop: the sync lowerer's goto into the step walker's loop
         * (cg->sync_outer_lctx, lower_walker_outer_jump) — admitted with
         * the statement below. A generator body opens no Domain (a checker
         * rule), so the plan owes such a jump no join. */
        /* An `if` routes to the goto machine when it holds a yield OR carries a
         * break/continue for an enclosing yield-bearing loop: a park-free
         * `if c: break` still cannot be a real C `if` (its `break;` would have
         * no C loop). SPELLED IDENTICALLY in emit_gen_branch — the two must
         * agree, and the emitter's copy is deliberately NOT `lctx != NULL &&
         * ...`: a break with no enclosing loop is a checker error, so the
         * narrower emitter test could only differ on an impossible program,
         * and there it would emit a bare `break;` at function scope
         * (uncompilable C) instead of reaching emit_gen_branch's loud fail. */
        if (st->kind == VELO_AST_IF &&
            (gen_subtree_has_yield(st) || block_has_own_loop_ctrl(st))) {
            if (!native_gen_if_ok_r(cg, mod, st, path)) {
                return false; /* named by native_gen_if_ok_r */
            }
            continue;
        }
        /* SPELLED IDENTICALLY in emit_gen_branch: a match that yields, or
         * one carrying a break/continue for an enclosing step loop
         * (the arms walk with the loop context, as the IF arm's
         * branches do). */
        if (st->kind == VELO_AST_MATCH &&
            (gen_subtree_has_yield(st) || block_has_own_loop_ctrl(st))) {
            if (!native_gen_match_ok(cg, mod, st, path)) {
                return false; /* named by native_gen_match_ok */
            }
            continue;
        }
        if (st->kind == VELO_AST_WHILE && gen_subtree_has_yield(st)) {
            /* Every break/continue in the body threads to a step loop's
             * goto labels (emit_gen_branch's loop context: the body, `if`
             * branches, `match` arms, a named one to any
             * enclosing step loop) except the one the exit plan says leaves
             * a defer body (plan_jump_leaves_defer). */
            if (plan_jump_leaves_defer(cg, st->b)) {
                if (plan_jump_unplanned(cg, st->b)) {
                    /* No plan entry: not checker drift (an earlier cg_fail, an
                     * OOM plan build), so a plain decline, never an abort. */
                    return CG_DECLINE(st, "the exit plan has no entry for a "
                                          "break/continue in this loop");
                }
                /* Checker twin: typecheck_stmt.c:2657 / :2706 (labelled). */
                return CG_CHECKER_BELT(st,
                                       "the exit plan has a break/continue in "
                                       "this generator loop that leaves a "
                                       "defer body (no walker threads that "
                                       "edge; the checker rejects it)");
            }
            if (st->flag) {
                /* Checker twin: typecheck_decl.c:3326 ("a coop loop cannot
                 * appear in %s"). */
                return CG_CHECKER_BELT(st, "a `coop while` in a generator "
                                           "body (checker: no coop loop in "
                                           "a generator)");
            }
            if (ctype_of(st->a) != CT_BOOL || !native_expr_ok(cg, mod, st->a)) {
                return CG_DECLINE(st, "this `while` condition does not lower "
                                      "in a generator body");
            }
            if (!native_gen_body_ok_r(cg, mod, st->b, path)) {
                return false; /* named by the body walk */
            }
            continue;
        }
        if (st->kind == VELO_AST_FOR && gen_subtree_has_yield(st)) {
            if (st->flag) {
                /* Checker twin: typecheck_decl.c:3326 ("a coop loop cannot
                 * appear in %s"). */
                return CG_CHECKER_BELT(st, "a `coop for` in a generator body "
                                           "(checker: no coop loop in a "
                                           "generator)");
            }
            const velo_ast_node_t *icall = NULL;
            const velo_ast_node_t *inner =
                native_gen_lazy_callee(st->b, &icall);
            if (inner != NULL) {
                /* Delegation: the inner generator lowers by its own step.
                 * Its args (and a method form's receiver) must be native;
                 * its body validates once per pull site (a cycle - recursive
                 * delegation - is fine: the decl is already on the path
                 * being validated, gen_gate_path). The UNWRAPPED call binds (a
                 * fallible delegation is `yield from inner(n)!`). */
                if (!gen_lazy_args_ok(cg, mod, icall, inner)) {
                    return false; /* named by gen_lazy_args_ok */
                }
                bool on_path = false;
                for (int k = 0; k < path->nseen; k++) {
                    if (path->seen[k] == inner) {
                        on_path = true;
                        break;
                    }
                }
                if (!on_path && !gen_gate_proven(path, inner)) {
                    if (path->nseen >= VELO_GEN_GATE_MAX_DEPTH) {
                        return CG_DECLINE(st, "this `yield from` chain nests "
                                              "more distinct generators than "
                                              "the gate walks "
                                              "(VELO_GEN_GATE_MAX_DEPTH)");
                    }
                    int at = path->nseen;
                    path->seen[path->nseen++] = inner;
                    /* `yield from` delegation — another declaration's body
                     * again; same reason as the gen_for site below. */
                    const velo_ast_node_t *dsaved =
                        cg_decline_scope_push(inner);
                    bool inner_ok =
                        native_gen_frame_ok(cg, inner) &&
                        native_gen_body_ok_r(cg, inner->mod_id, inner->b, path);
                    cg_decline_scope_pop(dsaved);
                    path->nseen = at;
                    if (inner_ok) {
                        gen_gate_remember(path, inner);
                    }
                    if (!inner_ok) {
                        /* Relay: the lines above are the delegated body's,
                         * named after IT; this one names the delegating
                         * statement in the outer body. */
                        return CG_DECLINE(st, "the generator this `yield "
                                              "from` delegates to does not "
                                              "lower (see the lines above)");
                    }
                }
                if (plan_jump_leaves_defer(cg, st->c)) {
                    if (plan_jump_unplanned(cg, st->c)) {
                        /* No plan entry: not checker drift (an earlier cg_fail,
                         * an OOM plan build), so a plain decline, never an
                         * abort. */
                        return CG_DECLINE(st,
                                          "the exit plan has no entry for a "
                                          "break/continue in this loop");
                    }
                    /* Checker twin: typecheck_stmt.c:2657 / :2706 (labelled).
                     */
                    return CG_CHECKER_BELT(st,
                                           "the exit plan has a break/continue "
                                           "in this generator loop that leaves "
                                           "a defer body (no walker threads "
                                           "that edge; the checker rejects "
                                           "it)");
                }
                if (!native_gen_body_ok_r(cg, mod, st->c, path)) {
                    return false; /* named by the body walk */
                }
                continue;
            }
            /* A plain for with a yield inside: a resumable RANGE (the
             * persisted loop var is the resume cursor) or a resumable INDEXED
             * list/string/set (the element var plus a per-site persisted
             * index) — the SAME two shapes the coop / park loops admit
             * (native_coop_for_ok, native_park_loop_ok), so the three gates
             * name one pair of predicates rather than three subsets. */
            if (plan_jump_leaves_defer(cg, st->c)) {
                if (plan_jump_unplanned(cg, st->c)) {
                    /* No plan entry: not checker drift (an earlier cg_fail, an
                     * OOM plan build), so a plain decline, never an abort. */
                    return CG_DECLINE(st, "the exit plan has no entry for a "
                                          "break/continue in this loop");
                }
                /* Checker twin: typecheck_stmt.c:2657 / :2706 (labelled). */
                return CG_CHECKER_BELT(st,
                                       "the exit plan has a break/continue in "
                                       "this generator loop that leaves a "
                                       "defer body (no walker threads that "
                                       "edge; the checker rejects it)");
            }
            if (!for_range_resumable_ok(cg, mod, st) &&
                !for_indexed_resumable_ok(cg, mod, st, /*hoist_ok=*/false) &&
                /* any other iterable but a comprehension (which builds only
                 * into a local) is evaluated once into the step frame */
                !(st->b != NULL && cg_comp_of(st->b, NULL) == NULL &&
                  for_indexed_resumable_ok(cg, mod, st, /*hoist_ok=*/true))) {
                return CG_DECLINE(st, "this yield-bearing `for` in a generator "
                                      "body is neither a resumable range nor "
                                      "a resumable indexed list/str/set");
            }
            if (!native_gen_body_ok_r(cg, mod, st->c, path)) {
                return false; /* named by the body walk */
            }
            continue;
        }
        if (st->kind == VELO_AST_BREAK || st->kind == VELO_AST_CONTINUE) {
            /* A break/continue at THIS level belongs to an enclosing
             * yield-bearing loop, which lowers as a goto machine — the
             * walker's loop context carries the step loops' done/cont labels
             * and emit_gen_branch emits the goto. Reaching here at all means
             * such a loop encloses it: a break outside any loop is a checker
             * error, and one inside a yield-FREE nested loop is contained in
             * that loop's real C form (this walk never descends into it).
             *
             * A NAMED target is admitted since emit_gen_branch
             * resolves it to the exit plan's target loop (loop_ctx_resolve)
             * instead of the innermost one — until then it declined here
             * (generator loops were outside named
             * break/continue natively, since the walker's goto always took
             * the innermost loop's labels). */
            continue;
        }
        /* No yield beneath: any ordinarily-native statement. A yield buried
         * in a construct without an arm above (a `with <file>` block, a
         * `select`, ...) falls here and declines via subtree_has_yield. */
        if (gen_subtree_has_yield(st)) {
            /* (Not a `defer` body: a yield there is a parse error,
             * DEC-568-10.) */
            return CG_DECLINE(st, "a yield inside this statement has no "
                                  "generator step arm (a `with` block, a "
                                  "`select` arm, ...)");
        }
        if (!native_stmt_ok(cg, mod, st)) {
            return CG_DECLINE(st, "this statement does not lower in a "
                                  "generator body");
        }
    }
    return true;
}

/* The public gate for a LAZY for-in site: iterable already classified by
 * native_gen_lazy_callee, which hands back both @p gen and @p call — the
 * UNWRAPPED call node, since a fallible pull site is `for x in gen(...)!` and
 * n->b is then the TRYPROP wrapping it. Taking @p call rather than
 * re-deriving it keeps the `!` unwrap in the classifier alone. Validates the
 * generator body (delegation recursion included) plus the site's own loop
 * body. */
static bool
native_gen_for_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                  const velo_ast_node_t *call, const velo_ast_node_t *gen)
{
    if (!native_gen_pull_ok(cg, mod, n, call, gen)) {
        return false; /* named by native_gen_pull_ok */
    }
    if (!native_block_ok(cg, mod, n->c)) {
        return CG_DECLINE(n, "the consumer body of this lazy generator pull "
                             "does not lower natively");
    }
    return true;
}

/* @ref native_gen_pull_ok (codegen_gate_internal.h). */
bool
native_gen_pull_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   const velo_ast_node_t *call, const velo_ast_node_t *gen)
{
    if (!gen_lazy_args_ok(cg, mod, call, gen)) {
        return false; /* named by gen_lazy_args_ok */
    }
    struct gen_gate_path *path = calloc(1, sizeof(*path));
    if (path == NULL) {
        return CG_DECLINE(n, "out of memory gating this lazy generator pull");
    }
    path->seen[0] = gen;
    path->nseen = 1;
    /* THIS WALKS THE GENERATOR'S BODY, not the consumer's, so the declines it
     * raises belong to `gen`. Without the scope push they are named after
     * whichever declaration is being gated and carry a line from `gen` — a
     * wrong attribution rather than a missing one. See cg_decline_scope_push.
     */
    const velo_ast_node_t *saved = cg_decline_scope_push(gen);
    bool gen_ok = native_gen_frame_ok(cg, gen) &&
                  native_gen_body_ok_r(cg, gen->mod_id, gen->b, path);
    cg_decline_scope_pop(saved);
    free((void *)path->proven);
    free(path);
    if (!gen_ok) {
        return CG_DECLINE(n, "the generator this lazy pull drives does not "
                             "lower (see the lines above)");
    }
    return true;
}
