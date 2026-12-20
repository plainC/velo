/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_classify_call.c
 * @brief C backend classification: the sync-call-to-async admission.
 *
 * extern_native_struct_c_size, the spawn-with-bare-name probe, the
 * cross-request check, the alias-free and fence rules for an async callee, the
 * protocol and
 * @extern dispatch signature checks, and call_to_async_ok_ex /
 * call_to_async_ok.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h> /* SIZE_MAX (extern_native_struct_c_size's sentinel) */
#include <string.h> /* memset */

#include "velo/config.h" /* VELO_CONFIG_PAYLOAD_MAX — the future's inline cell */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/extern_ffi.h"  /* fixed-width field classification */
#include "velo/lang/extern_plan.h" /* the recorded @extern plan */
#include "velo/lang/meta.h"
#include "velo/lang/type.h" /* velo_lang_type_eq */

/* The C byte size a native (transparent) `@extern` struct's fields add up to
 * under natural C alignment, declaration order — velo_lang_extern_struct_model,
 * the SAME classify-then-finish steps compiler.c's extern_view_field uses
 * (velo_lang_extern_scalar_ctype per field, then
 * velo_lang_extern_layout_finish), and the model native's layout asserts
 * check, so this gate's size bound can never disagree
 * with what the VM would compute for the identical declaration (DEC-CX-4's
 * modelled-offset contract, extended to the size check Slice B needs). Every
 * field must itself be a scalar boundary type — the contract every other
 * transparent-struct site here already assumes (extern_scalar_c_type's cast in
 * the arg-pack loops); a field that isn't, or a struct with more fields than
 * the layout can model, makes the size UNKNOWABLE, so this returns SIZE_MAX
 * (the caller's <= bound then declines rather than silently admitting an
 * unmeasured shape). */
static size_t
extern_native_struct_c_size(const velo_ast_node_t *sdecl)
{
    velo_extern_struct_layout_t lay;
    return velo_lang_extern_struct_model(sdecl, &lay) ? lay.size : SIZE_MAX;
}

/* Does @p node's subtree contain an ORDINARY `spawn` statement whose own call
 * passes the bare identifier @p name — positionally or by keyword — as an
 * argument? THE ONE HAZARD a BORROWED Socket/File handle cannot
 * survive, and the reason its admission below is not "provably only reads"
 * the way a struct's or a sum/protocol's is.
 *
 * A `Chan[T]` (the crossing table's CG_CROSS_CHAN cell for
 * VELO_LANG_CROSS_SYNC_ ASYNC_ARG, codegen_cross.c) has no per-task POOL and
 * nothing to own, so sharing its raw cell is safe under ANY further use, a
 * further spawn included. A Socket/File is NOT like that: every task —
 * including the hidden spawn+await this ruling mints — owns its handles through
 * its OWN embedded pool array, closed at THAT task's own terminate
 * (docs/lang/README.md's "Moving a handle into a spawned task"). Admitting a
 * Socket/File argument here BORROWS it: the hidden child's parameter field is a
 * raw copy of the pointer, deliberately never pushed into the child's own pool
 * array (call_to_async_ok's emitter skips the ordinary spawn-arg
 * CT_SOCKET/CT_FILE move for THIS spawn — see its own comment). That is sound
 * for every use except one: if the SAME borrowed value then crosses an ORDINARY
 * spawn as ITS OWN argument, `velo_lang_socket_pool_move`/`_file_pool_move`
 * (socket.c/file.c) searches the SPAWNING task's own pool array for it and
 * swap-removes it there — but the borrowing child's own pool array never held
 * it (the true owner is some ancestor frame, never this one), so the search
 * silently misses, the handle is pushed into the grandchild's pool ANYWAY
 * (`s->owner` is overwritten regardless), and the TRUE owner's pool array still
 * lists the same pointer — a double free the first of the two pools to tear
 * down commits.
 *
 * MEASURED against the VM's own model to be sure this is a real backend
 * asymmetry, not merely unimplemented native plumbing: the VM's sync call
 * never mints a second `vm_state_t` at all — it is an ordinary in-frame
 * call, sharing the SAME `vm->socket_pool`/`file_pool` the caller already
 * owns — so a spawn from inside the sync-called body moves the handle out
 * of the ONE real pool that ever held it. Sound there by construction, and
 * exactly what a genuinely separate native child task struct cannot
 * reproduce.
 *
 * This is why the admission below does NOT reduce to a param_is_read_only
 * walk: ordinary socket/file traffic (`sock_read`, `sock_send`, `accept`,
 * `.close()`) all PARK, so every one of them is itself async and would trip
 * that walker's generic "any bare mention not otherwise carved out is
 * beyond reads" rule — exactly the ordinary use borrowing exists to admit.
 * This predicate instead names the ONE actually-unsound shape directly. A
 * single-level walk of @p node (the callee's own body) suffices —
 * interprocedural forwarding needs no recursion here, because every further
 * hop (a plain spawn elsewhere, or a further sync-call-to-async) is
 * independently re-vetted at ITS OWN call site by this same admission
 * family when the compiler reaches it, the architecture every other arm of
 * async_call_inputs_alias_free already relies on. A renamed alias
 * (`s2 = s; spawn f(s2) inside d`) is NOT tracked — the checker's own
 * move-tracking (mark_moved_spawn_args) has the identical gap for an
 * ordinary spawn today (a plain spawn already cannot see through a rename),
 * so this predicate does not newly introduce that hole, only inherits it.
 *
 * The walk is velo_ast_spawns_with_bare_name, shared with the checker's
 * tc_check_sync_handle_moves, which already rejects a sync call of such a
 * callee: this decline is the native backstop behind it. */
static bool
node_spawns_with_bare_name(const velo_ast_node_t *node, const char *name,
                           uint32_t len)
{
    return velo_ast_spawns_with_bare_name(node, name, len);
}

/* Does the extra proof obligation @p req (a crossing cell's .req) hold for
 * parameter @p prm of declaration @p decl? THE ONE DISPATCH
 * every E2 (VELO_LANG_CROSS_SYNC_ASYNC_ARG) and E3
 * (VELO_LANG_CROSS_METHOD_RECEIVER) call site reads instead of calling
 * param_is_read_only / node_uses_receiver_ beyond_rw /
 * node_spawns_with_bare_name itself, so a new req value (or a change to an
 * existing proof's walk) is wired into every reader at once. static: every
 * reader lives in this TU (forward-declared above method_ receiver_mode, the
 * first of them). The table file (codegen_cross.c) never performs an AST walk
 * itself (DEC-314-1's "codegen-only" scope is about WHERE the semantic half
 * lives, not about the table growing its own walkers).
 *
 * @p prm / @p decl->b MAY be NULL, and each @p req answers that
 * DIFFERENTLY — read the one it names, not a blanket rule:
 *   - NONE / CHECKER_MOVE: always true, regardless (NONE needs no proof;
 *     CHECKER_MOVE's proof is the checker's own, mark_moved_spawn_args,
 *     DEC-314-1, never re-asked here).
 *   - READ_ONLY: delegates to param_is_read_only, which is false for a
 *     NULL @p prm (param_is_read_only_rec's own first check) — so a NULL
 *     receiver FAILS this proof, not vacuously passes it.
 *   - RW_DIRECT / NO_FURTHER_SPAWN: both need @p prm and @p decl->b to
 *     walk, but reach opposite answers when either is NULL — RW_DIRECT
 *     requires them non-NULL to even ATTEMPT the walk (so NULL FAILS, the
 *     safe direction for a receiver crossing: struct_param_cross_mode's own
 *     NULL check short-circuits to CG_RECV_DECLINE before ever reaching
 *     here, so this arm is defensive, not load-bearing); NO_FURTHER_SPAWN
 *     has no shape to check without them, so NULL PASSES (nothing to
 *     forward into a further spawn) — the same direction node_spawns_
 *     with_bare_name's own pre-table call site took (`if (prm != NULL &&
 *     node_spawns_with_bare_name(...))`, i.e. skip the check, not decline,
 *     when prm is NULL). */
bool
cg_cross_req_ok(const cg_t *cg, velo_lang_cross_req_t req,
                const velo_ast_node_t *decl, const velo_ast_node_t *prm)
{
    switch (req) {
    case VELO_LANG_CROSS_REQ_NONE:
    case VELO_LANG_CROSS_REQ_CHECKER_MOVE:
        return true;
    case VELO_LANG_CROSS_REQ_READ_ONLY:
        return param_is_read_only(cg, decl, prm);
    case VELO_LANG_CROSS_REQ_RW_DIRECT:
        return param_rw_borrow_ok(cg, decl, prm);
    case VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN:
        return prm == NULL || decl->b == NULL ||
               !node_spawns_with_bare_name(decl->b, prm->text, prm->text_len);
    }
    /* Unreachable: -Werror=switch proves every velo_lang_cross_req_t value has
     * a case above (the identical posture codegen_cross.c's own exhaustive
     * switches take). */
    return false;
}

/* The decline when a struct or container parameter fails both proofs and
 * its callee's result may share a value with it (param_result_may_alias). */
static const char *const CG_RESULT_ALIAS_DECLINE =
    "sync-call-to-async: the callee's result may share a value with an "
    "argument it borrows (the result is copied; the VM hands back the same "
    "object)";

/* Does NOTHING the CALLER can still reach enter @p decl BY REFERENCE at this
 * call? THE ALIAS-FREEDOM PROOF of the sync-call-to-async ruling, and the
 * reason a BY-REFERENCE RESULT may cross it at all.
 *
 * The two backends model the call differently and the difference is exactly
 * about aliasing: the VM blocks the caller and runs the callee against the
 * caller's OWN values in place (one object, two readers), while native lowers
 * the call to a spawn whose arguments are deep-copied into the child's region
 * (two objects). Those models are indistinguishable iff no by-reference value
 * the caller still holds after the call is reachable inside the callee — which
 * is what this predicate establishes, one input at a time, now entirely
 * through ONE table lookup per input (VELO_LANG_CROSS_SYNC_ASYNC_ARG for
 * every ordinary argument, VELO_LANG_CROSS_METHOD_RECEIVER for `self` — see
 * codegen_cross.c's cross_sync_async_arg / cross_method_receiver for each
 * class's cell, and cg_cross_req_ok for how a cell's `.req` proof is checked):
 *   - the RECEIVER (a method call): struct_param_cross_mode admits CG_RECV_COPY
 *     when the body uses it no further than an immutable field read
 *     (VELO_LANG_CROSS_REQ_READ_ONLY, param_is_read_only — whose walker's own
 * doc carries the four ways a laxer version was defeated), or CG_RECV_BORROW
 *     when it is used no further than a direct field read/write
 *     (VELO_LANG_CROSS_REQ_RW_DIRECT);
 *   - every ARGUMENT: immutable-shareable (a scalar / enum / char / bool, or a
 *     str, which the spawn region machinery SHARES because it is immutable),
 *     an @extern HANDLE — a raw C-owned pointer passed unchanged on BOTH
 *     backends, so the pointee is never copied and there is nothing to
 *     diverge — a `Chan[T]` (the CG_CROSS_CHAN cell): the SAME
 *     "nothing to diverge" argument, generalised — a channel is mutable
 *     (send/recv changes queue state) but its handle is the IDENTICAL pool
 *     cell on both backends, so sharing it is exactly the use the crossing
 *     exists for, whatever the callee does with it — or a
 *     NATIVE struct the callee provably only READS
 * (VELO_LANG_CROSS_REQ_READ_ONLY) and that can cross the spawn boundary, or
 * a SUM/PROTOCOL value the callee provably only READS the SAME WAY
 * and that can cross the spawn boundary (checked on the WHOLE FAMILY behind the
 * tag rather than the one concrete struct the caller happens to pass, because
 * the callee's own generated C parameter is the family's shared velo_cgproto
 *     shape regardless of which implementor crosses at this call), or a
 *     List/Set/Dict/Tensor argument the callee provably only READS the SAME
 *     WAY.
 *     "Provably only reads" includes forwarding the
 *     argument BARE into a `spawn` inside the callee's own body: param_is_
 *     read_only's walker (node_uses_binding_beyond_reads' own doc, third
 *     carve-out) counts that as a read unconditionally, because a spawn's
 *     positional struct/list argument is independently deep-copied at the
 *     spawn call regardless of what the spawned child's body goes on to do
 *     with it. A MUTATED container or Tensor argument still DECLINES (an
 *     unconditional BORROW is unsound: a growth lands in the hidden child's
 *     arena), as does a tuple or a struct-keyed Dict of a sum/protocol. Or a
 *     `Socket`/`File`
 *     — BORROWED rather than read-only-proved, unlike every arm above: a
 *     park-heavy builtin (`sock_read`, `accept`, `.close()`) would trip a
 *     read-only walk on ordinary traffic, so this arm instead names the one
 *     shape that is actually unsound (VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN ->
 *     node_spawns_with_bare_name) — the callee forwarding the SAME handle
 *     into a further ORDINARY spawn, which owns a pool the borrow was never
 *     entered into.
 *
 * READ BY exactly one site, async_callee_fences_ok, and READ BEFORE ITS RESULT
 * FENCE on purpose — the ordering is the citation. Every by-REFERENCE result
 * that fence admits (a str, a fallible struct ok half, and a plain native
 * struct) is deep-copied out of the child's region on the
 * native side while the VM hands back the callee's own object; that is
 * observationally identical only when the returned object cannot ALSO be
 * reached from the caller — i.e. only when the callee had nothing of the
 * caller's to return. A callee whose inputs are alias-free can only return a
 * value it built itself. Weaken this predicate and the result fence silently
 * loses its argument: `return <param>` would share on the VM and copy on
 * native, the one class this whole family exists to refuse. */
static bool
async_call_inputs_alias_free(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *decl, bool is_method,
                             const velo_bind_result_t *res)
{
    /* The per-IMPLEMENTATION half of the receiver rule: the VM runs the
     * blocked call against the caller's receiver IN PLACE while the spawn
     * hands the child a SNAPSHOT, so a method that writes through `self` (or
     * lets it escape) would silently diverge. Which receiver EXPRESSION may
     * cross is the caller's half (a concrete struct, or a
     * velo_cgproto); whether this body only reads (or
     * only reads and directly writes) it is this one's —
     * struct_param_cross_mode is the one predicate the emitter reads for the
     * SAME question, so a mode this admits is a mode lower_native_async_
     * spawn_call can pack. */
    size_t self_off = is_method ? 1 : 0;
    const velo_ast_node_t *recv =
        is_method && decl->items.count > 0 ? decl->items.items[0] : NULL;
    if (is_method &&
        struct_param_cross_mode(cg, decl, recv) == CG_RECV_DECLINE) {
        if (param_result_may_alias(cg, decl, recv)) {
            return CG_DECLINE(decl, CG_RESULT_ALIAS_DECLINE);
        }
        return CG_DECLINE(decl, "sync-call-to-async: method uses self beyond "
                                "field reads or a direct field write, or "
                                "passes it to a callee that does (the VM "
                                "shares the receiver; a spawn either "
                                "snapshots or borrows it)");
    }
    /* @p res is already BOUND (velo_ast_bind_call, in the caller —
     * async_callee_fences_ok): a keyword argument and an omitted
     * trailing default both arrive here as the parameter's own value, so
     * `res->fixed[i]` pairs with parameter `i + self_off` unconditionally —
     * no separate kwarg refusal or positional-index assumption is needed any
     * more. */
    bool rw_borrow = decl_has_rw_borrow(cg, decl);
    for (size_t i = 0; i < (size_t)res->nfixed; i++) {
        const velo_ast_node_t *arg = res->fixed[i];
        if (arg == NULL) {
            continue; /* an Out[T] param: unreachable, decl is never @extern
                        here (node_is_complex_extern_call routes those
                        elsewhere before this fence ever runs). */
        }
        const velo_ast_node_t *prm = i + self_off < decl->items.count
                                         ? decl->items.items[i + self_off]
                                         : NULL;
        /* An omitted DEFAULT resolves in the CALLEE's own module. */
        uint16_t amod = bound_arg_mod(prm, arg, decl, mod);
        cg_ctype_t act = ctype_of(arg);
        /* Checked on the PARAM, not the argument (mirroring
         * native_spawn_ok's own `pt` read right above its identical
         * disjunction): a concrete struct value widened to a sum/protocol
         * parameter keeps `act == CT_STRUCT` at the ARGUMENT node — the
         * widening is a property of the PARAMETER's declared type, which
         * only param_ctype sees. Read before the generic classification
         * below so a widened struct argument classifies as SUM_PROTOCOL,
         * not STRUCT — the identical asymmetry E1's own cross_spawn_arg
         * documents (codegen_cross.c). */
        cg_ctype_t pt = prm != NULL ? param_ctype(cg, prm) : CT_VOID;
        cg_cross_class_t cls;
        cg_cross_ctx_t cctx;
        if (pt == CT_SUM || pt == CT_PROTOCOL) {
            /* prm->a may be NULL here: param_ctype answers CT_SUM for an
             * UNANNOTATED param too (rtype inferred, no annotation node) —
             * the pre-table code was NULL-safe through cgproto_type_
             * crosses_boundary_ok's own `ty == NULL` guard, and the
             * CONTAINER cell below declines the same way on a NULL ctx->t,
             * so this preserves that rather than dereferencing prm->a
             * unconditionally (review finding). */
            cls = CG_CROSS_SUM_PROTOCOL;
            cctx.ct = pt;
            cctx.t = prm->a != NULL ? prm->a->rtype : NULL;
        } else if (prm != NULL && prm->a != NULL &&
                   (pt == CT_OPTIONAL || node_is_nullable(prm->a) ||
                    (pt == CT_STRUCT && arg->kind == VELO_AST_NONE))) {
            /* a `T | None` parameter takes a T or a None, a struct one a
             * None: the crossing is the parameter's (an optional crosses as
             * its payload does) */
            cctx.ct = pt;
            cctx.t = prm->a->rtype;
            cls = cg_cross_classify(pt, cctx.t);
        } else {
            cls = cg_cross_classify(act, arg->rtype);
            cctx.ct = act;
            cctx.t = arg->rtype;
        }
        /* One cg_crossing() call decides every class (sum/protocol, struct,
         * Chan, Socket/File, List/Set/Dict, funnel) — codegen_cross.c's
         * cross_sync_async_arg holds each cell. The req check runs BEFORE the
         * mode check: every struct/sum-protocol/container cell
         * carries VELO_LANG_CROSS_REQ_READ_ONLY regardless of whether its SHAPE
         * is boundary-copyable (its own doc), so an argument that fails BOTH
         * proofs still reports "beyond field reads", never the shape
         * funnel. */
        if (cls == CG_CROSS_STRUCT && param_is_borrowable_struct(cg, prm)) {
            /* a struct argument's mode is the SAME predicate a
             * receiver's is (struct_param_cross_mode: COPY, a read-only or
             * written-through BORROW, or DECLINE) — the emitter's ordinary-
             * argument loop reads it too. E2's STRUCT cell is consulted
             * inside it. A parameter whose result may share a value with it
             * names that (H1); otherwise the "beyond field reads" text. */
            if (struct_param_cross_mode(cg, decl, prm) == CG_RECV_DECLINE) {
                if (param_result_may_alias(cg, decl, prm)) {
                    return CG_DECLINE(decl, CG_RESULT_ALIAS_DECLINE);
                }
                return CG_DECLINE(decl, "sync-call-to-async: the callee uses "
                                        "this struct argument beyond field "
                                        "reads, or passes it to a callee "
                                        "that does (the VM shares the "
                                        "reference; a spawn deep-copies)");
            }
            if (!native_expr_ok(cg, amod, arg)) {
                return CG_DECLINE(decl, "sync-call-to-async: an argument "
                                        "does not lower");
            }
            continue;
        }
        if (cls == CG_CROSS_CONTAINER &&
            param_is_borrowable_container(cg, prm)) {
            /* A List/Set/Dict parameter written through (or read beside a
             * written borrow) crosses by BORROW in the caller's frame, as a
             * struct does (container_param_cross_mode); a read-only one
             * keeps the cell's COPY below. */
            cg_receiver_mode_t cm = container_param_cross_mode(cg, decl, prm);
            if (cm == CG_RECV_BORROW) {
                if (!native_expr_ok(cg, amod, arg)) {
                    return CG_DECLINE(decl, "sync-call-to-async: an argument "
                                            "does not lower");
                }
                continue;
            }
            if (cm == CG_RECV_DECLINE &&
                param_result_may_alias(cg, decl, prm)) {
                return CG_DECLINE(decl, CG_RESULT_ALIAS_DECLINE);
            }
        }
        if (rw_borrow && (copied_arg_reaches_struct(cls, cctx.t) ||
                          (!decl_rw_borrows_direct(cg, decl) &&
                           copied_arg_aliases_borrow(cg, decl, cls, cctx.t)))) {
            /* decl_has_rw_borrow's aliasing rule one class
             * over: a sum/protocol, container, tuple, Array or function
             * argument still crosses by COPY, so a value it shares with a
             * struct the callee ALSO writes through a borrowed parameter
             * (`c.add_all([c])`, `two(b, b.xs)`) would be a stale snapshot
             * natively while the VM shares one object, and storing the copy
             * through the borrow would outlive its per-argument region
             * (copied_arg_aliases_borrow). No per-element borrow exists, so
             * the pair declines; a container of scalars/strs that shares
             * nothing with the borrow still crosses. */
            return CG_DECLINE(decl, "sync-call-to-async: a copied argument "
                                    "may share a value with a struct the "
                                    "callee writes through a borrow (the VM "
                                    "shares both)");
        }
        cg_crossing_t cr =
            cg_crossing(cg, VELO_LANG_CROSS_SYNC_ASYNC_ARG, cls, &cctx);
        if (!cg_cross_req_ok(cg, cr.req, decl, prm)) {
            /* A switch on cr.req, not an if/else chain on cls — so
             * -Werror=switch catches the NEXT req value a cell here ever
             * sets, the exact class of miss a review already caught once
             * (CONTAINER first shipped falling through to the Socket/File
             * branch below). cg_cross_req_ok(NONE, ...) is unconditionally
             * true, so this whole branch is unreached for it — no separate
             * `cr.req != VELO_LANG_CROSS_REQ_NONE` guard needed. */
            const char *msg;
            switch (cr.req) {
            case VELO_LANG_CROSS_REQ_NONE:
            case VELO_LANG_CROSS_REQ_CHECKER_MOVE:
                /* Unreachable: NONE always passes cg_cross_req_ok; no E2
                 * cell ever sets CHECKER_MOVE (that's E1's Socket/File
                 * move, a different edge). Named rather than asserted,
                 * matching this file's usual posture toward a shape no
                 * caller produces. */
                msg = NULL;
                break;
            case VELO_LANG_CROSS_REQ_READ_ONLY:
                if (cls == CG_CROSS_SUM_PROTOCOL) {
                    msg = "sync-call-to-async: the callee uses this "
                          "sum/protocol argument beyond field reads, or "
                          "passes it to a callee that does (the VM shares "
                          "the reference; a spawn deep-copies)";
                } else if (cls == CG_CROSS_STRUCT) {
                    msg = "sync-call-to-async: the callee uses this struct "
                          "argument beyond field reads, or passes it to a "
                          "callee that does (the VM shares the reference; a "
                          "spawn deep-copies)";
                } else if (cls == CG_CROSS_ARRAY) {
                    msg = "sync-call-to-async: the callee uses this "
                          "Array/Tensor argument beyond reads (for/len/index/"
                          "reduce), or passes it to a callee that does (the "
                          "VM shares the reference; a spawn deep-copies)";
                } else {
                    /* CG_CROSS_CONTAINER, the only other class
                     * READ_ONLY ever names at this edge. "Beyond reads", not
                     * "beyond field reads" — a List/Set/Dict has no fields;
                     * the proof is the FOR/len/INDEX carve-outs instead
                     * (node_uses_binding_beyond_reads' own doc). */
                    msg = "sync-call-to-async: the callee uses this "
                          "List/Set/Dict argument beyond reads (for/len/"
                          "index), or passes it to a callee that does (the "
                          "VM shares the reference; a spawn deep-copies)";
                }
                break;
            case VELO_LANG_CROSS_REQ_RW_DIRECT:
                /* Unreachable: no E2 cell sets RW_DIRECT (that is E3's
                 * receiver-only tier). */
                msg = NULL;
                break;
            case VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN:
                /* Only Socket/File carries this req at this edge. */
                msg = "sync-call-to-async: this Socket/File argument is "
                      "forwarded into a further spawn inside the callee "
                      "(the borrow has no pool entry there to move out of)";
                break;
            }
            return CG_DECLINE(decl, msg);
        }
        if (cr.mode == CG_CROSS_MODE_DECLINE) {
            return CG_DECLINE(decl, cr.reason);
        }
        if (!native_expr_ok(cg, amod, arg)) {
            return CG_DECLINE(decl,
                              "sync-call-to-async: an argument does not lower");
        }
    }
    return true;
}

static bool async_callee_fences_bound(const cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *decl,
                                      bool is_method, bool allow_void,
                                      const velo_bind_result_t *resp);

/* The per-CALLEE half of the sync-call-to-async admission: everything the
 * ruling asks of the DECLARATION a call resolves to, of the INPUTS that reach
 * it (async_call_inputs_alias_free — the receiver's body use and the
 * arguments), and of the RESULT it hands back — with no opinion about which
 * receiver EXPRESSION may cross the spawn boundary, because that half differs
 * between a concrete struct receiver and a PROTOCOL one and belongs to the
 * callers. @p is_method says @p decl's items[0] is `self`, so the call's
 * positional arguments pair against the params at an offset of one.
 *
 * ONE COPY, because the ruling has a SECOND reader: a
 * protocol-dispatched async call runs these fences once per reachable
 * implementation (every arm of the tag switch spawns its own concrete child,
 * so every arm must clear the same fences), and two inline copies of an
 * admission rule on two axes is the drift class this file's named predicates
 * exist to prevent.
 *
 * @p allow_void admits a `-> None` callee's RESULT too -- ONLY
 * when the caller is the EXPR_STMT hoist (hoisted_async_call_ok's own doc
 * says why a match subject and a binding never pass true here): there is
 * nothing to bind a None into, so those two positions keep declining it by
 * name ("the result type does not cross the await") exactly as before this
 * parameter existed. Protocol dispatch (proto_async_dispatch_ok) passes the
 * caller's answer through to every implementation. */
static bool
async_callee_fences_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       const velo_ast_node_t *decl, bool is_method,
                       bool allow_void)
{
    size_t self_off = is_method ? 1 : 0;
    /* The child fences native_spawn_ok carries, mirrored: no @extern
     * coroutine (its spawn path has its own gate this shape does not run),
     * and the callee itself native. The ARITY fence is
     * the velo_ast_bind_call below, which admits an omitted trailing default
     * or a keyword argument exactly as native_spawn_ok's own bind does.
     * (The checker rejects any call to the entry `main`.) */
    if (velo_lang_meta_is_coroutine_extern(decl)) {
        return CG_DECLINE(decl,
                          "sync-call-to-async: callee is an @extern coroutine");
    }
    /* No request-channel fence: a callee that takes or answers a call works
     * on its caller's owed replies (task_borrows_caller_owed), as a VM frame
     * works on its task's. */
    /* NO DOMAIN FENCE HERE. The original ruling refused a
     * callee that opens a `with Domain()` outright, as one more item in the
     * "child fences native_spawn_ok carries, mirrored" list above. That
     * premise EXPIRED: OWNER-ness and CHILD-ness became
     * independent axes (a task can be both, and the struct / terminate /
     * spawn-site emitters carry them independently), and native_spawn_ok
     * itself stopped refusing a Domain-opening target — `spawn serve(...)
     * inside d` of a Domain owner is what examples/http_hello.velo has been
     * lowering on ever since. The mirror was therefore refusing a shape its
     * original stands on, and the same expired-premise argument that removed
     * the "a spawned child spawns at its own top level" fence for the
     * implicit-owner chain removes this one.
     *
     * WHAT CARRIES THE REAL QUESTION INSTEAD: async_call_inputs_alias_free,
     * right below. The callee's Domain changes nothing about aliasing — its
     * children are reached by `spawn`, which DEEP-COPIES a struct argument on
     * BOTH backends (measured: a `mut` spawn parameter writing through its
     * struct leaves the spawner's field at 6 on the VM and on native alike),
     * so a Domain adds no way for the callee to hand the caller's object to
     * anyone. What the callee returns is still something it built itself, and
     * the RESULT fences below judge that crossing exactly as they do for a
     * Domain-less callee.
     *
     * AND THE JOIN IS THE CALLEE'S OWN: a `with Domain()` joins its children
     * on every exit edge (the Domain escape edge), so the
     * future the caller awaits is fulfilled only after the callee's whole
     * scope has closed — the blocked-caller semantics the VM gives a plain
     * call. A
     * fault in a grandchild propagates through that join to the caller's
     * await, and a deadline expiring inside the callee cancels its children
     * and fails the await, on both backends (both pinned).
     *
     * This function judges the CALLEE. */
    if (!task_is_native(cg, decl)) {
        return CG_DECLINE(decl, "sync-call-to-async: callee does not lower");
    }
    /* Bound through velo_ast_bind_call — the SAME resolver
     * native_spawn_ok's own bind uses, and the arity fence itself now: a
     * keyword argument (any order) and an omitted trailing default both
     * resolve to the parameter they fill, rather than requiring every
     * parameter written at the call site. Run before the alias-freedom proof
     * below, which reads the bound arguments (including a filled default) in
     * place of the call's own written ones.
     *
     * Two failure causes, two messages, and their reachability DIFFERS —
     * probed, not assumed. The `*args`/`**kwargs` one is LIVE: a vararg/
     * kwargs param binds fine and is refused right below (`decline:
     * slow@3: sync-call-to-async: the callee takes *args or **kwargs`).
     * The bind FAILURE is a belt for the checker-less compile path: every shape
     * that fails to bind (an unknown kwarg name, a duplicate, a positional
     * colliding with a kwarg, a genuinely missing argument) is a CHECKER
     * error first, so it never reaches this gate on the normal path —
     * annotated anyway because a gate that cannot say why it refused is the
     * thing one interrogates most, but do not expect to pin it. */
    velo_bind_result_t res;
    char errbuf[128];
    const velo_ast_node_t *at;
    /* Through a protocol the call's keywords name the SLOT's parameters,
     * which line up with every implementation's by position. */
    const velo_ast_node_t *slot = proto_dispatch_slot(cg, n);
    if (velo_ast_bind_call(n, slot != NULL ? slot : decl, self_off,
                           VELO_AST_BIND_MAX, &res, errbuf, sizeof errbuf,
                           &at) != 0) {
        /* Checker twin: the call's own bind (typecheck_sig_call.c
         * check_task_sig_call, velo_ast_bind_call) is a checker error first. */
        return CG_CHECKER_BELT(decl, "sync-call-to-async: the call does not "
                                     "bind to the callee's parameters "
                                     "(checker: call binding)");
    }
    return async_callee_fences_bound(cg, mod, decl, is_method, allow_void,
                                     &res);
}

/* async_callee_fences_ok past its bind: the callee fences on an argument
 * vector @p res already bound to @p decl's parameters (a call through a
 * function value binds one per arm, fnval_arm_bind). */
static bool
async_callee_fences_bound(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *decl, bool is_method,
                          bool allow_void, const velo_bind_result_t *resp)
{
    velo_bind_result_t res = *resp;
    if (res.vararg_param != NULL || res.kwargs_param != NULL) {
        return CG_DECLINE(decl, "sync-call-to-async: the callee takes *args/"
                                "**kwargs");
    }
    /* THE ALIAS-FREEDOM PROOF, and it runs BEFORE the result fence because
     * the result fence reads it (async_call_inputs_alias_free's own doc
     * carries the argument): every by-REFERENCE result admitted below is
     * deep-copied on the native side and shared on the VM's, which is
     * observationally identical only for a value the callee built itself. */
    if (!async_call_inputs_alias_free(cg, mod, decl, is_method, &res)) {
        return false; /* reports its own refusal */
    }
    cg_ctype_t rt = task_ret_ctype(cg, decl);
    if (rt == CT_VOID) {
        /* a `-> None` callee admitted ONLY when the whole
         * result is discarded (see @p allow_void's own doc on this
         * function) -- there is no destination for a None value to cross
         * into, so a LET/ASSIGN binding or a match subject keeps declining
         * this exactly as before allow_void existed. NOT a crossing-table
         * cell: admission depends on @p allow_void, a
         * call-site parameter no cell carries, so this one check stays
         * inline rather than being folded into
         * VELO_LANG_CROSS_SYNC_ASYNC_RESULT's CG_CROSS_OTHER funnel (whose text
         * is the SAME string, but whose answer is never conditional). */
        if (!allow_void) {
            return CG_DECLINE(decl, "sync-call-to-async: the result type "
                                    "does not cross the await");
        }
    } else {
        /* A STRUCT result crosses exactly as one crosses any other task
         * boundary: an @extern HANDLE rides the raw pointer
         * unchanged on both backends, and a NATIVE velo struct is
         * deep-copied out of the child's region into one the owner adopts
         * on the await — the same {value, region} read a spawn's annotated
         * `await` of the same task performs (emit_await_region_read), and
         * the same copy the fallible form crosses
         * (a `-> T ! E` whose ok half is a struct). A FALLIBLE callee's
         * union crosses by reference exactly as the spawn/
         * Domain-await gates admit it — the ok half must be one
         * eu_cname_buf can render (int/float/bool/str, or a
         * boundary-copyable struct); the error half always crosses
         * (velo_cgproto_copy). This is the shape a `v = f() !` TRYPROP root
         * reaches via native_tryprop_root_ok, which routes an async-callee
         * operand through THIS gate rather than through native_expr_ok's
         * plain-call arm (which declines every async callee outright — it
         * has no plain symbol to call).
         *
         * both, plus the scalar/enum/str admission and the
         * generic funnel, are now VELO_LANG_CROSS_SYNC_ASYNC_RESULT cells
         * (codegen_cross.c's cross_sync_async_result) — no `req` here (the
         * alias-freedom proof that makes a by-reference result safe to
         * copy out already ran, at E2/E3, above this point in the SAME
         * function — async_call_inputs_alias_free's own doc: "READ BY
         * exactly one site... and READ BEFORE ITS RESULT FENCE on
         * purpose"). struct_decl_crosses_boundary_ok is the DECL-level twin
         * of the predicate domain_await_ok asks of a spawn's awaited
         * result, so the two admissions cannot drift into disagreeing about
         * which structs a boundary takes — a struct with a field no
         * velo_cguser_<T>___I___copy can deep-copy (a List of List) declines
         * here as it declines there. The one difference is this edge's own: a
         * handle field moves (struct_type_moves_handles).
         *
         * WHY THIS IS NOT A DIVERGENCE: "spawn deep-copies while the VM
         * shares" is only observable if the caller can ALSO reach the returned
         * object. It cannot — async_call_inputs_alias_free ran above, so
         * nothing of the caller's entered the callee by reference and the
         * struct/union/scalar the callee returns is one it built itself. */
        cg_cross_ctx_t rctx = {.ct = rt, .t = task_ret_type(decl)};
        cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_SYNC_ASYNC_RESULT,
                                       cg_cross_classify(rt, rctx.t), &rctx);
        if (cr.mode == CG_CROSS_MODE_DECLINE) {
            return CG_DECLINE(decl, cr.reason);
        }
    }
    return true;
}

/* The admission of a sync-call-to-async whose CALLEE is chosen at run
 * time by a PROTOCOL receiver's tag. The dispatch is async-shaped as a WHOLE
 * whenever ANY reachable implementation parks (node_is_proto_async_dispatch) —
 * the simplest sound rule, and the one the emitter implements: every arm of
 * the tag switch spawns its implementation's state machine, a non-parking one
 * included, so a sync implementation simply runs to completion inside its
 * first slice and the caller's await finds the future already ready. The
 * alternative (a per-arm split between a plain call and a spawn) would make
 * the caller's park path conditional on a run-time tag for no observable
 * gain.
 *
 * Every arm must therefore clear the SAME per-callee fences a direct call to
 * that method would (async_callee_fences_ok, once per pair) — one
 * inadmissible implementation declines the whole dispatch, because the tag is
 * not known until run time and a switch with a missing arm is not a lowering.
 * The receiver's own crossing is the protocol twin of the concrete rule: the
 * {tag, obj} velo_cgproto is deep-copied into the chosen child's region by the
 * same velo_cgproto_copy the boundary walk vets, so the whole protocol must be
 * boundary-copyable. @p allow_void as for async_callee_fences_ok. */
static bool
proto_async_dispatch_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                        bool allow_void)
{
    const velo_ast_node_t *slot = proto_dispatch_slot(cg, n);
    if (slot == NULL) {
        return false; /* unreachable: the shape test resolved it */
    }
    const velo_ast_node_t *recv = n->a->a;
    if (!cgproto_type_boundary_copyable(cg, recv->rtype) ||
        !native_expr_ok(cg, mod, recv)) {
        return CG_DECLINE(slot, "sync-call-to-async: the protocol receiver "
                                "does not cross the spawn boundary");
    }
    const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
    const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
    size_t count =
        proto_dispatch_impls(cg, n, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
    if (count == 0) {
        return CG_DECLINE(slot, "sync-call-to-async: no struct provides this "
                                "protocol slot natively");
    }
    if (count > VELO_CG_MAX_PROTO_IMPLS) {
        return CG_DECLINE(slot, "sync-call-to-async: more protocol "
                                "implementations than the dispatch switch "
                                "holds (VELO_CG_MAX_PROTO_IMPLS)");
    }
    for (size_t i = 0; i < count; i++) {
        if (!async_callee_fences_ok(cg, mod, n, mds[i], /*is_method=*/true,
                                    allow_void)) {
            return false;
        }
    }
    return true;
}

/* @ref fnval_arm_bind (codegen_classify_internal.h). */
bool
fnval_arm_bind(const cg_t *cg, const velo_ast_node_t *call,
               const struct cg_fnval_arm *arm, velo_bind_result_t *res)
{
    memset(res, 0, sizeof *res);
    const velo_ast_node_t *b = arm->bind_call;
    size_t n = b->items.count;
    if (n != arm->child->items.count || n > VELO_AST_BIND_MAX) {
        return false;
    }
    const velo_ast_node_t *lam =
        arm->lambda >= 0 ? cg->lambdas[arm->lambda] : NULL;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *a = b->items.items[i];
        int k = lam != NULL ? lambda_arg_param(lam, a) : (int)i;
        if (a->kind == VELO_AST_KWARG ||
            (k >= 0 && (size_t)k >= call->items.count)) {
            return false;
        }
        res->fixed[i] = k >= 0 ? call->items.items[k] : a;
        res->fixed_src[i] = (int16_t)k;
    }
    res->nfixed = (int)n;
    res->ncall = (int)call->items.count;
    return true;
}

/* The admission of a call through a function value that can wait: a
 * DISPATCH on the record's spawn entry (lower_native_fnval_dispatch_spawn).
 * The callee value and the arguments lower as a plain call through the
 * value's would (the pure arm runs `fn` in place); every arm must clear the
 * callee fences a direct sync call of its task would, on the arguments it
 * spawns with (fnval_arm_bind: the call's own, a forwarding lambda's
 * captures read from the record). A capture crosses as an argument does,
 * so a result that may share one declines by name (H1). One inadmissible
 * arm declines the whole call: the target is not known until run time. */
static bool
fnval_async_dispatch_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (!native_expr_ok(cg, mod, n->a) ||
        fn_type_decline(cg, n->a->rtype, "") != NULL ||
        !call_value_args_match(cg, n)) {
        return CG_DECLINE(n, "sync-call-to-async: the function value or its "
                             "arguments do not lower as a call through a "
                             "value");
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (!native_expr_ok(cg, mod, n->items.items[i])) {
            return CG_DECLINE(n, "sync-call-to-async: an argument of a call "
                                 "through a function value does not lower");
        }
    }
    cg_fnval_arm_t arms[VELO_CG_MAX_FNVAL_ARMS];
    size_t count =
        fnval_call_arms(cg, n, arms, VELO_CG_MAX_FNVAL_ARMS, /*candidates=*/
                        false);
    if (count > VELO_CG_MAX_FNVAL_ARMS) {
        return CG_DECLINE(n, "sync-call-to-async: more values that can wait "
                             "share this function type than the dispatch "
                             "switch holds (VELO_CG_MAX_FNVAL_ARMS)");
    }
    for (size_t i = 0; i < count; i++) {
        velo_bind_result_t res;
        if (!fnval_arm_bind(cg, n, &arms[i], &res)) {
            return CG_DECLINE(n, "sync-call-to-async: a value's arguments do "
                                 "not bind to the task it spawns");
        }
        if (velo_lang_meta_is_coroutine_extern(arms[i].child) ||
            !task_is_native(cg, arms[i].child)) {
            return CG_DECLINE(arms[i].child, "sync-call-to-async: callee does "
                                             "not lower");
        }
        if (!async_callee_fences_bound(cg, mod, arms[i].child,
                                       /*is_method=*/false,
                                       /*allow_void=*/false, &res)) {
            return false;
        }
    }
    return true;
}

/* @ref async_call_bind_converts (codegen_classify_internal.h). */
bool
async_call_bind_converts(const velo_ast_node_t *st, const velo_ast_node_t *call)
{
    const struct velo_lang_type *bt =
        (st->kind == VELO_AST_LET || st->kind == VELO_AST_ASSIGN) &&
                st->a != NULL
            ? st->a->rtype
            : NULL;
    return bt != NULL && call != NULL && call->rtype != NULL &&
           !velo_lang_type_eq(tsubst_resolve(bt), tsubst_resolve(call->rtype));
}

/* @ref async_call_bind_type_ok (codegen_classify_internal.h). */
bool
async_call_bind_type_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (st == NULL || st->b == NULL || !async_call_bind_converts(st, st->b)) {
        return true;
    }
    if (node_is_complex_extern_call(cg, mod, st->b) &&
        ctype_of(st->b) == CT_STRUCT) {
        return CG_DECLINE(st, "a runtime=\"complex\" '@extern' struct result "
                              "is bound to a name of another type (its read "
                              "writes through the binding's name)");
    }
    return true;
}

/* Does every argument of runtime= `@extern` plan @p dp cross a dispatch: a
 * row, a str (deep-copied), an opaque handle or a native (transparent)
 * struct? The one argument rule of both dispatch signatures below. */
static bool
extern_dispatch_args_ok(const velo_lang_extern_decl_plan_t *dp)
{
    for (uint8_t c = 0; c < dp->nslots; c++) {
        velo_extern_ctype_t k = dp->slots[c].kind;
        bool row = velo_lang_extern_ctype_c_name(k) != NULL;
        if (!row && k != VELO_EXTERN_STR && k != VELO_EXTERN_HANDLE &&
            k != VELO_EXTERN_STRUCT_PTR) {
            return false;
        }
        if (dp->slots[c].out) {
            return false;
        }
    }
    return true;
}

/* THE one signature fence for a COMPLEX extern DECLARATION (S7b review
 * Blocker: the fences lived only at the CALL gate, so an UNCALLED
 * declaration still got a wrapper the fences never saw — a `-> None`
 * return emitted `(int64_t)<void call>`, green --emit-c, uncompilable
 * C). Read by BOTH call_to_async_ok's admission (the authority; its
 * per-shape messages are best-effort dispatch after this says no) AND
 * emit_extern_cpx_wrappers, which SKIPS a declaration this refuses —
 * safe, because no call site can be admitted. Scalars/handles for args
 * and return, plus — since scheduler-scale Slice A — a native
 * (transparent) struct ARG; no Out[T]; not None; and — since Slice B —
 * a native (transparent) struct RESULT no larger than
 * VELO_CONFIG_PAYLOAD_MAX (128) bytes.
 *
 * Slice A's struct ARG is INPUT-ONLY, on BOTH backends (DEC-CX-3): the
 * C call reads the packed struct during the tier-thread trampoline
 * before native's job frees its arg block, so native is a pure input,
 * exactly mirroring runtime="noreturn" below — but unlike noreturn, a
 * COMPLEX caller DOES resume, and the VM's own post-await
 * velo_lang_extern_dispatch_result -> extern_unmarshal (extern_ffi.c)
 * writes a struct arg's C-mutated fields BACK into the caller's velo
 * struct on the sync wrapper's path. Left alone, that VM writeback
 * would silently diverge from native (which never attempts one for a
 * complex call): a C function that mutates the struct would read back
 * mutated on the VM and unmutated on native. So `extern_unmarshal`'s
 * complex-dispatch call site now passes writeback=false for a struct
 * arg — the ONE suppression this slice adds, scoped to that call site
 * only; the SYNC wrapper (velo_lang_extern_call) keeps its writeback
 * unchanged. See extern_unmarshal's own doc in extern_ffi.c.
 *
 * Slice B's struct RESULT (DEC-CX-2) needs no such input-only carve-out:
 * velo_promise_fulfill COPIES the payload into the future's own inline
 * 128-byte cell SYNCHRONOUSLY, before native's tier thread frees its arg
 * block (future.c / extern_pool.c) — the existing fulfil-then-free order
 * already works for any payload that FITS, unlike the arg-writeback
 * question Slice A had to resolve. What bounds it instead is the cell
 * itself: a struct bigger than VELO_CONFIG_PAYLOAD_MAX cannot ride it, so
 * this fence measures the struct's DECLARED size
 * (extern_native_struct_c_size, which mirrors the VM's own layout math over
 * the same declared fields) and declines above the cap (DEC-CX-5) as a
 * FIRST bound — review Blocker: DEC-CX-4 legitimately lets a transparent
 * struct declare only a leading prefix of the real C record, so this
 * modelled size can pass while the real header type is bigger. The emitted
 * C's own `_Static_assert(sizeof(<real type>) <= VELO_CONFIG_PAYLOAD_MAX,
 * …)` (emit_extern_cpx_wrappers) is the exact backstop for that gap — the
 * only place the real size is knowable, since only a C compiler reads the
 * header — so truncation is closed by the PAIR, not by this fence alone. */
bool
complex_extern_signature_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *decl)
{
    (void)mod;
    /* THE RECORDED PLAN: every argument already resolved
     * by the checker -- a row, a str (S7b-3: the wrapper deep-copies,
     * velo__extern_strdup; the job owns the copy, freed after the raw
     * call), a handle or a native (transparent) struct (both cross as an
     * ARG, see the doc above). Any other shape is refused here as the belt
     * (the checker already refuses a List / Emit / Array[U8] argument on a
     * runtime= dispatch). */
    const velo_lang_extern_decl_plan_t *dp = cg_extplan(cg, decl);
    if (dp == NULL || dp->coroutine || !extern_dispatch_args_ok(dp)) {
        return false;
    }
    if (dp->nouts > 0) {
        return false;
    }
    if (dp->ret.kind == VELO_EXTERN_STR) {
        /* A str RETURN stays declined: the raw-8-byte fulfil cannot own a
         * pool allocation minted on the tier thread. */
        return false;
    }
    /* A None return is LEGAL since GIR1 (g_main_loop_run was the named
     * customer): the call lowers as a BARE STATEMENT park (dispatch +
     * await-discard). The checker DOES accept a None BINDING, so the
     * binding position is re-fenced BY NAME in call_to_async_ok's
     * complex arm (review: the first cut claimed the binding was
     * impossible by typing — false — and silently admitted it). The
     * trampoline emitter carries the VOID arm (no store), which is
     * what retires the void-cast Blocker the old refusal guarded.
     *
     * Slice B: a native (transparent) struct result is admitted only when
     * it fits the future's inline payload cell — see this function's own
     * doc for why the cap, not an ownership question, is what gates it. */
    if (dp->ret.kind == VELO_EXTERN_STRUCT_VAL &&
        extern_native_struct_c_size(dp->ret.sdecl) > VELO_CONFIG_PAYLOAD_MAX) {
        return false;
    }
    return true;
}

/* The NORETURN twin (same review, the pre-existing S7a hole reproduced
 * verbatim): args scalars/handles/native-structs only — the return is
 * None by checker contract. Read by emit_extern_nrt_wrappers' skip; the
 * call gate keeps its named per-shape declines.
 *
 * S7b-3 STRUCT (residue): a native (transparent) @extern struct
 * argument is admitted here too — a runtime="noreturn" dispatch is
 * fire-and-forget, so the arg block (and the embedded C-layout member
 * the struct is packed into, emit_extern_nrt_wrappers) is never read
 * again after the raw call; there is no caller to hand a writeback to
 * and none is attempted, exactly mirroring the VM's own dispatch
 * (velo_lang_extern_dispatch marshals the struct once, synchronously,
 * before posting the job; the VM never unmarshals a noreturn call's
 * callbuf either).
 *
 * scheduler-scale Slice A: the COMPLEX twin above now admits the same
 * struct-ARG shape too, but for a different reason — COMPLEX has a
 * caller that resumes, so admitting it needed an explicit input-only
 * ruling (DEC-CX-3: suppress the VM's post-await writeback for a
 * struct arg on the complex-dispatch path only) rather than falling
 * out for free the way it does here. A native struct RESULT is
 * meaningless here (a runtime="noreturn" declaration's return type is
 * None by checker contract) — the COMPLEX twin's own RESULT arm is
 * where Slice B's admission (bounded to 128 bytes) lives. */
bool
noreturn_extern_signature_ok(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *decl)
{
    (void)mod;
    /* A str (S7b-3: deep-copied, kept forever -- the mainloop borrow), a
     * handle or a native (transparent) struct: each crosses (see the doc
     * comment above); the recorded plan resolved every one. */
    const velo_lang_extern_decl_plan_t *dp = cg_extplan(cg, decl);
    return dp != NULL && !dp->coroutine && extern_dispatch_args_ok(dp);
}

/* Is a CT_STRUCT crossing a task boundary an @extern HANDLE — a
 * body-less `@extern struct`, whose decl carries `flag`?
 *
 * THE NAMED PREDICATE for every site that grants the handle exemption,
 * because they are one rule on ONE AXIS and must agree by construction:
 * call_to_async_ok's RESULT type fence, complex_extern_signature_ok's
 * RESULT arm, the complex-extern call gate's return arm, and — the
 * load-bearing pairing — byref_copy_kind's ARG_COPY_NONE arm in
 * codegen_async.c: the ARG fence's entire safety argument is "the spawn
 * pack will not copy it", so the fence and the pack reading two copies
 * of this condition is exactly the drifted-duplicate class the
 * named-predicate rule exists to prevent. Neither
 * noreturn_extern_signature_ok's struct ARG arm (S7b-3) nor
 * complex_extern_signature_ok's struct ARG arm (scheduler-scale Slice A)
 * reads this predicate any more: a fire-and-forget dispatch, and now an
 * input-only complex dispatch too, both admit a native/transparent
 * struct argument (see each one's own doc). A RESULT still reads it —
 * a HANDLE result rides the raw pointer fulfil unconditionally, while a
 * native/transparent struct result (Slice B) is admitted alongside it
 * only up to the future's inline payload cell (extern_native_struct_c_size,
 * DEC-CX-5) — so the two non-scalar RESULT shapes are not a strict
 * binary on this predicate alone, though this predicate still tells them
 * apart at every site above.
 *
 * A handle is a raw C-owned POINTER and both backends pass it AS IS: the
 * VM hands the boundary the pointer; native packs it through the spawn's
 * handle ARG_COPY_NONE arm (no region, no copy). Nothing copies the
 * pointee, so the VM's shared-reference semantics survive verbatim —
 * which is exactly what a NATIVE velo struct cannot promise (spawn
 * deep-copies while the VM shares), and why one keeps declining while
 * the other is admitted.
 *
 * A handle RESULT is asymmetric on purpose, and the asymmetry is
 * load-bearing: the CHILD settles it through the SCALAR fulfil (a raw
 * 8-byte pointer — struct_decl_boundary_copyable bails on extern
 * structs, so no region rides along), while the OWNER's await takes the
 * CT_STRUCT by-ref arm and reads a 16-byte {value, region} PAIR
 * (boundary_value_is_byref classifies by ctype alone). That narrower-
 * payload read is CORRECT because the pair local is zero-initialised
 * and velo_future_get clamps to the future's size — the region half
 * stays NULL, and adopt/track/destroy are all NULL-safe. Those two
 * defenses are the reason this works, not an accident to rediscover:
 * see boundary_value_is_byref's doc for the same contract from the
 * consumer's side. */
bool
struct_is_extern_handle(const velo_ast_node_t *sdecl)
{
    return sdecl != NULL && sdecl->flag;
}

/* Is this async-callee CALL admissible as a ROOT-position park (the
 * sync-call-to-async ruling, slice A)? The fences preserve the VM's
 * blocked-caller sharing semantics exactly:
 * - every ARG is immutable-shareable (a scalar/enum/char/bool, or a str —
 *   which the spawn region machinery SHARES) and itself native, OR an
 *   @extern HANDLE, which is a raw C-owned pointer passed unchanged on
 *   BOTH backends (the pointee is never copied, so there is nothing to
 *   diverge). A mutable by-ref arg (list/set/dict/NATIVE struct/…)
 *   DECLINES: spawn's deep-copy isolation would silently diverge from the
 *   VM's shared-reference semantics (the caller is blocked, the callee
 *   mutates in place).
 * - the RESULT is a non-void scalar or str, an @extern handle — the handle
 *   for the same pointer-crosses-as-is reason (it rides the future's raw
 *   int64 fulfil) — a fallible `T ! E` whose ok half crosses,
 *   or a NATIVE velo struct that is boundary-copyable, which
 *   rides the same {value, region} await read a spawn's result does. For a
 *   COMPLEX `@extern` callee the struct-result rule is a different one
 *   (scheduler-scale Slice B): the C record rides the future's inline
 *   128-byte payload cell, so a bigger one stays declined.
 * - plain positional binding (no varargs/kwargs this slice).
 *
 * @p allow_void is the ONLY difference from the public
 * call_to_async_ok below (which always passes false): it lets a `-> None`
 * VELO callee's result fence pass, for the EXPR_STMT hoist alone -- see
 * async_callee_fences_ok's own doc for why the two other callers (a
 * LET/ASSIGN binding, a match subject) must never pass true. The
 * complex-extern arm right below ignores it -- that arm already has its own
 * None-return rule (GIR1's bare-statement carve-out), separately named
 * "a None-returning runtime=\"complex\" '@extern' lowers as a BARE
 * STATEMENT". The protocol arm passes it to every implementation: a
 * statement `c.run()` whose `run` parks and returns None is the hoist's
 * shape too. */
bool
call_to_async_ok_ex(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    bool allow_void)
{
    if (!node_is_async_user_call(cg, mod, n)) {
        return false;
    }
    /* node_is_async_user_call already proved n non-NULL (its own first line);
     * restated for the analyzer, which does not otherwise carry that fact
     * across the call. */
    assert(n != NULL);
    if (node_is_complex_extern_call(cg, mod, n)) {
        /* THE S7b COMPLEX-EXTERN ADMISSION (its own fences — the velo-
         * callee fences below read bodies/receivers an extern has not
         * got): positional args only, every param supplied, each arg a
         * SCALAR or an opaque HANDLE (a str borrows arena-backed cgstr
         * bytes, and the arena's never-hold-across-a-yield rule makes
         * the borrow unsafe in native even though the VM's pool borrow
         * is safe — deep-copy or decline, v1 declines; a native-struct
         * arg's heap pack is the same follow-up), and a scalar/handle
         * RETURN (the raw-8-byte fulfil the await park reads; str and
         * struct-value returns and Out[T] tuples need the region
         * machinery — declined named). */
        const velo_ast_node_t *xdecl = callee_task_decl(cg, mod, n);
        if (xdecl == NULL) {
            return false; /* unreachable: the shape resolved it */
        }
        const velo_lang_extern_decl_plan_t *xdp0 = cg_extplan(cg, xdecl);
        if (xdp0 != NULL && xdp0->ret.kind == VELO_EXTERN_VOID) {
            /* A None return in BINDING position: GIR1 lifted the
             * SIGNATURE fence (the bare-statement shape is the legal
             * consumer), which would otherwise silently admit `v =
             * none_call()` here too — the checker DOES bind None
             * (review Should-fix: the lift's "impossible by typing"
             * claim was false), and the lowering would velo_future_get
             * into a dead slot. Refuse the position by name instead. */
            return CG_DECLINE(xdecl,
                              "a None-returning runtime=\"complex\" "
                              "'@extern' lowers as a BARE STATEMENT, not a "
                              "binding (there is no value to bind)");
        }
        /* nit: complex_extern_signature_ok's authority check at the end of
         * this arm is what actually decides — the call-shape fences below
         * (positional, every param, native args) apply either way. */
        if (n->items.count != xdecl->items.count) {
            return CG_DECLINE(xdecl, "a runtime=\"complex\" call: not every "
                                     "param supplied positionally");
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (n->items.items[i]->kind == VELO_AST_KWARG ||
                !native_expr_ok(cg, mod, n->items.items[i])) {
                return CG_DECLINE(xdecl,
                                  "a runtime=\"complex\" call: positional "
                                  "native args only (S7b v1)");
            }
        }
        /* A struct ARG (native/transparent or handle) is admitted as of
         * scheduler-scale Slice A — input-only, see
         * complex_extern_signature_ok's doc — so there is no per-shape
         * message to give here any more; the authority check below still
         * has the last word on an unresolvable param. */
        if (xdp0 != NULL && xdp0->nouts > 0) {
            return CG_DECLINE(xdecl,
                              "a runtime=\"complex\" '@extern' with Out[T] "
                              "does not lower yet (the VM runs it)");
        }
        const velo_lang_extern_decl_plan_t *xdp = xdp0;
        if (xdp != NULL && xdp->ret.kind == VELO_EXTERN_STR) {
            return CG_DECLINE(xdecl,
                              "a str-returning runtime=\"complex\" "
                              "'@extern' does not lower yet (the VM runs "
                              "it)");
        }
        if (xdp != NULL && (xdp->ret.kind == VELO_EXTERN_STRUCT_VAL ||
                            xdp->ret.kind == VELO_EXTERN_HANDLE)) {
            const velo_ast_node_t *rs = xdp->ret.sdecl;
            if (rs != NULL && !struct_is_extern_handle(rs)) {
                /* A native (transparent) struct return: Slice B admits it
                 * up to the future's inline payload cell — the OVERSIZE
                 * case gets its own message rather than folding into the
                 * generic "does not lower yet" below, since DEC-CX-5 is a
                 * real, permanent boundary rather than unimplemented work. */
                if (extern_native_struct_c_size(rs) > VELO_CONFIG_PAYLOAD_MAX) {
                    return CG_DECLINE(
                        xdecl, "a runtime=\"complex\" '@extern' returning a "
                               "native struct larger than "
                               "VELO_CONFIG_PAYLOAD_MAX (128) bytes does not "
                               "lower (the VM runs it)");
                }
            } else if (!struct_is_extern_handle(rs)) {
                return CG_DECLINE(xdecl,
                                  "a runtime=\"complex\" '@extern' return "
                                  "of this type does not lower yet (the VM "
                                  "runs it)");
            }
        }
        if (!complex_extern_signature_ok(cg, mod, xdecl)) {
            /* The AUTHORITY has the last word: a shape the per-message
             * arms above miss must decline, never fall through admitted
             * (the drift the one-predicate rule exists to prevent). */
            return CG_DECLINE(xdecl,
                              "this runtime=\"complex\" '@extern' "
                              "signature does not lower yet (the VM runs "
                              "it)");
        }
        return true;
    }
    if (node_is_proto_async_dispatch(cg, mod, n)) {
        /* a PROTOCOL receiver names no static callee, so the
         * velo-callee resolution below cannot judge this shape at all. Its own
         * arm runs the same per-callee fences once per reachable
         * implementation. */
        return proto_async_dispatch_ok(cg, mod, n, allow_void);
    }
    if (node_is_fnval_async_call(cg, n)) {
        /* A function value names no static callee either: one arm per
         * value of its type that can wait. */
        return fnval_async_dispatch_ok(cg, mod, n);
    }
    const velo_ast_node_t *decl = callee_task_decl(cg, mod, n);
    const velo_ast_node_t *method =
        decl == NULL ? callee_method_decl(cg, n) : NULL;
    if (decl == NULL) {
        decl = method;
    }
    if (decl == NULL) {
        return false; /* unreachable: the shape test above resolved it */
    }
    if (method != NULL) {
        /* The RECEIVER-EXPRESSION half (the per-callee half lives in
         * async_callee_fences_ok): the receiver becomes the child's `self`
         * spawn argument — a method's param list already carries `self`
         * first — so it must cross the boundary the way any struct spawn arg
         * does. */
        const velo_ast_node_t *recv = n->a->a;
        /* A BORROWED receiver (struct_param_cross_mode) crosses as the
         * caller's pointer, so its shape need not be boundary-copyable —
         * a struct holding a Socket/TlsConn. */
        bool recv_borrows =
            method->items.count > 0 &&
            struct_param_cross_mode(cg, method, method->items.items[0]) ==
                CG_RECV_BORROW;
        if (ctype_of(recv) != CT_STRUCT ||
            (!recv_borrows && !struct_crosses_boundary_ok(cg, recv)) ||
            !native_expr_ok(cg, mod, recv)) {
            return CG_DECLINE(decl, "sync-call-to-async: method receiver does "
                                    "not cross the spawn boundary");
        }
    }
    return async_callee_fences_ok(cg, mod, n, decl, method != NULL, allow_void);
}

/* The public entry point: every caller except the EXPR_STMT hoist
 * (hoisted_async_call_ok) wants the ordinary rule, where a `-> None` callee
 * still declines ("the result type does not cross the await") because there
 * is a real destination — a LET/ASSIGN binding or a match subject — that a
 * None value cannot fill. See call_to_async_ok_ex's own doc for the one
 * caller that passes true instead. */
bool
call_to_async_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    return call_to_async_ok_ex(cg, mod, n, /*allow_void=*/false);
}
