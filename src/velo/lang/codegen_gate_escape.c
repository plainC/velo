/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's per-binding region-reclaim ESCAPE gate (split from
 * codegen_gate.c; the family's overview is codegen_gate.c's header, the
 * cross-file seam codegen_gate_internal.h): whether a by-ref
 * await/select/recv binding's value can live in a per-binding region slot
 * the adopt site reclaims (binding_value_escapes and the consume-safely
 * shapes), the single-take rule for a future-bound slot, and the
 * collect_region_slot_bindings collector the task emitters call. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/chan_bind_plan.h" /* velo_lang_chan_binding_releases */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/escape.h" /* velo_lang_escape_callee_visit */
#include "velo/lang/meta.h"   /* velo_lang_meta_is_coroutine_extern */
#include "velo/lang/token.h"

/* ==================== Per-binding region reclaim (option B) ==================
 *
 * A by-ref await/select/recv BINDING adopts one region per crossing; tracked
 * in the task's velo__regions pool those regions are freed only at terminate,
 * so a long-lived loop grows linearly. The escape gate below decides, per
 * binding NAME, whether the bound value can instead live in a per-binding
 * region SLOT (`<name>___I___brgn`) that the adopt site RECLAIMS: destroy the
 * previous slot region, park the new one. That is sound only if nothing else
 * still points into the previous region — `s = velo__pl.velo__v` is a borrow.
 *
 * The gate errs HARD toward declining: a wrong decline costs a bounded leak
 * (the pool path, freed at terminate — today's behavior); a wrong accept is a
 * use-after-free. Only the shapes proven to CONSUME the value are safe;
 * everything unrecognised escapes. The must-not-reclaim corpus in
 * tests/lang_cases pins the declines a sharper future analysis must keep. */

static bool
node_is_ident_named(const velo_ast_node_t *n, const char *nm, uint32_t nl)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text_len == nl &&
           memcmp(n->text, nm, nl) == 0;
}

/* A ctype whose value is a self-contained machine word — reading or passing
 * one cannot carry a pointer into the binding's region. (Distinct from
 * ct_is_scalar, which excludes enums.) */
static bool
binding_ct_is_word(cg_ctype_t ct)
{
    return ct_is_scalar(ct) || ct == CT_ENUM;
}

/* @p seen/@p nseen is the visited stack of declarations already on this
 * escape-analysis path — see callee_param_safe's doc comment below for why a
 * MUST-NOT-ESCAPE walk cannot reuse the generator gate's optimistic cycle
 * rule. Empty/0 at the top-level call (collect_slot_candidate seeds it with
 * the task itself); callee_param_safe extends it by exactly one frame per
 * call it recurses into. */
static bool binding_value_escapes(const cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n, const char *nm,
                                  uint32_t nl, const velo_ast_node_t **seen,
                                  int nseen);

static bool
binding_escapes_children(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         const char *nm, uint32_t nl,
                         const velo_ast_node_t **seen, int nseen)
{
    if (binding_value_escapes(cg, mod, n->a, nm, nl, seen, nseen) ||
        binding_value_escapes(cg, mod, n->b, nm, nl, seen, nseen) ||
        binding_value_escapes(cg, mod, n->c, nm, nl, seen, nseen)) {
        return true;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (binding_value_escapes(cg, mod, n->items.items[i], nm, nl, seen,
                                  nseen)) {
            return true;
        }
    }
    return false;
}

/* callee_param_safe recurses into the CALLEE'S OWN BODY rather than refusing
 * every interprocedural consumption whenever ANY reachable extern anywhere
 * could take a pointer. A program-wide bound would be sound (an extern's body
 * is never analysed) but coarse: importing `regex`/`sys`/`datetime` — each
 * one declaring a single str-taking extern — would disable BOTH
 * interprocedural arms for the WHOLE program, even for a call chain that never
 * goes near that extern. Recursing per call site keeps the identical safety
 * argument (a pointer-taking extern reached ANYWHERE on the path is still a
 * hard escape) while scoping it to the path actually walked. */

/* Cycle/depth guard for the recursion below: the same seen[]/nseen stack
 * shape as the generator-delegation gate (native_gen_body_ok_r), but NOT its
 * cycle rule. That gate is a syntax-shape check, where a cycle already on the
 * path is "fine" (the shape is being proved by the very walk that is
 * currently inside it). This is a MUST-NOT-ESCAPE analysis instead: a callee
 * revisited mid-proof has not finished being proved, so treating the cycle as
 * "fine" would be an optimistic guess, not a derived fact — the sound answer
 * for an unresolved cycle here is ESCAPE. Depth is bounded and the cap is
 * LOUD (CG_DECLINE, never a silent `return false`) — a silent cap at the
 * bottom of a call chain is exactly where a reader most needs the rule
 * named, and it is the one point in this recursion the design explicitly
 * calls out as loud. 32 matches VELO_GEN_GATE_MAX_DEPTH: no real call chain
 * anywhere in the stdlib or examples/ comes close, so the cap is exercised
 * only by an adversarial (or accidental deeply-recursive) chain. */
#define VELO_CG_ESCAPE_GATE_MAX_DEPTH VELO_LANG_ESCAPE_MAX_DEPTH

/* The body half of callee_param_safe: @p callee's own body, under its own
 * name for the parameter, with the extended visited path. */
typedef struct cps_ctx {
    const cg_t *cg;
    const char *pnm;
    uint32_t pnl;
} cps_ctx_t;

static bool
callee_param_body_escapes(void *vctx, const velo_ast_node_t *callee,
                          const velo_ast_node_t **seen, int nseen)
{
    const cps_ctx_t *ctx = vctx;
    /* Entering ANOTHER declaration's body — its own declines must be named
     * after it, not after whatever declaration the outer walk was gating
     * (see cg_decline_scope_push's own doc comment). */
    const velo_ast_node_t *saved = cg_decline_scope_push(callee);
    bool escapes = binding_value_escapes(ctx->cg, callee->mod_id, callee->b,
                                         ctx->pnm, ctx->pnl, seen, nseen);
    cg_decline_scope_pop(saved);
    return escapes;
}

/* True if handing the region value bound to some name at a call site to
 * @p callee's parameter spelled (@p pnm, @p pnl) cannot leak it past
 * @p callee's return — the core of option A: recurse into the callee's OWN
 * body rather than closing the channel program-wide.
 *
 * THE DISCIPLINE IS SHARED: velo_lang_escape_callee_visit
 * (velo/lang/escape.h) is the one copy of how a must-not-escape walk enters a
 * callee — the scope predicate (escape.c) enters callees through it too — and
 * this function is its ctype-side adapter. The rules, in order:
 *
 * @p callee must have an analysable body: a body-less decl is either a real
 * `@extern` — the one remaining sink a body could reach (C code is free to
 * retain a pointer past the call), so reaching one here is ALWAYS an escape,
 * independent of that parameter's own C type (a byref-eligible caller-side
 * binding can only be passed to a callee parameter whose declared type
 * matches it, so any body-less callee reached with the tracked value at all
 * is, by construction, reached at a non-scalar parameter) — or a `@native`
 * task, which this function trusts:
 * its C is velo's own, with
 * a known signature and no channel or region reachable from it.
 *
 * A callee already on @p seen is a cycle (mutual or direct recursion) and is
 * therefore an escape too, per this function's own doc comment above — sound
 * and, combined with the depth cap, guarantees termination: a mutually
 * recursive pair is caught within two frames, never an unbounded walk. The
 * depth cap is the one answer this adapter makes LOUD (CG_DECLINE). */
static bool
callee_param_safe(const cg_t *cg, const velo_ast_node_t *callee,
                  const char *pnm, uint32_t pnl, const velo_ast_node_t **seen,
                  int nseen)
{
    cps_ctx_t ctx = {.cg = cg, .pnm = pnm, .pnl = pnl};
    bool escapes = true;
    switch (velo_lang_escape_callee_visit(
        callee, seen, nseen, callee_param_body_escapes, &ctx, &escapes)) {
    case VELO_LANG_CALLEE_WALKED:
        return !escapes;
    case VELO_LANG_CALLEE_TRUSTED:
        return true;                  /* @native */
    case VELO_LANG_CALLEE_UNRESOLVED: /* unresolvable callee = escape */
    case VELO_LANG_CALLEE_EXTERN:     /* extern-reach = escape */
    case VELO_LANG_CALLEE_CYCLE:      /* on the path already: escape */
        return false;
    case VELO_LANG_CALLEE_DEPTH:
        return CG_DECLINE(callee, "region-slot escape recursion exceeds "
                                  "VELO_CG_ESCAPE_GATE_MAX_DEPTH");
    }
    return false;
}

/* True if printing @p arg — a print() argument literally naming the tracked
 * binding (see the CALL arm's print branch below) — cannot leak it: a
 * CT_STRUCT value runs its OWN `__str__` (mirroring the print dispatcher's
 * struct arm, velo__render_str_struct, exactly — an absent `__str__` renders
 * the opaque `#<Name>` form and touches nothing), recursed via
 * callee_param_safe with that method's own first-parameter spelling (methods
 * are never required to spell it "self" — see check_method, which binds
 * `sym_define(tc, p->text, ...)` for every parameter including the receiver). A
 * CT_SUM (sum) value's RUNTIME tag picks which variant's `__str__` actually
 * runs, unknown to this static analysis — "protocol/sum dispatch = all impls":
 * mirroring the sum render descriptor's variant table (rd_sum,
 * codegen_render_desc.c), every declared variant that HAS a `__str__` must be
 * safe, a variant with none contributing nothing to check (its own render is
 * the opaque form). Any other ctype's render never calls a user method on the
 * ARGUMENT'S OWN identity — only a nested element could (a struct inside a
 * List, say), which is out of scope here exactly as it is out of scope for
 * @ref binding_value_escapes's own ATTR arm (a field read, not this
 * function, decides whether reaching THAT element even matters) — so it is
 * unconditionally safe. */
static bool
print_arg_str_safe(const cg_t *cg, const velo_ast_node_t *arg,
                   const velo_ast_node_t **seen, int nseen)
{
    cg_ctype_t ct = ctype_of(arg);
    if (ct == CT_STRUCT) {
        const velo_ast_node_t *sd =
            arg->rtype != NULL ? arg->rtype->sdecl : NULL;
        if (sd == NULL) {
            return true; /* unresolved struct type: the opaque form */
        }
        const velo_ast_node_t *strm = method_of(sd, "__str__", 7);
        return strm == NULL ||
               callee_param_safe(cg, strm, strm->items.items[0]->text,
                                 strm->items.items[0]->text_len, seen, nseen);
    }
    if (ct == CT_SUM) {
        const velo_ast_node_t *sumdecl = sum_decl_of_type(arg->rtype);
        if (sumdecl == NULL) {
            return true;
        }
        for (size_t i = 0; i < sumdecl->items.count; i++) {
            const velo_ast_node_t *v = sumdecl->items.items[i];
            const velo_ast_node_t *vs =
                find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
            const velo_ast_node_t *strm =
                vs != NULL ? method_of(vs, "__str__", 7) : NULL;
            if (strm != NULL &&
                !callee_param_safe(cg, strm, strm->items.items[0]->text,
                                   strm->items.items[0]->text_len, seen,
                                   nseen)) {
                return false;
            }
        }
        return true;
    }
    return true;
}

/* True if `nm.m(...)` — a method/protocol-dispatched call whose RECEIVER is
 * @p nm itself (verified by the caller) — cannot leak @p nm past the call: nm
 * reaches `self` at every possible runtime target, so EVERY one must prove
 * safe under callee_param_safe, and the call's return must be a word (or
 * None — checked once per target, since a protocol's implementations may in
 * principle differ, though the checker's shared-signature contract makes
 * them agree in practice).
 *
 * A concrete struct receiver has exactly one target (callee_method_decl). A
 * PROTOCOL receiver may reach any of its satisfying structs' implementations
 * — proto_dispatch_impls, the SAME membership rule the async dispatch switch
 * and its thunk emitter already agree the dispatch can reach — so "every
 * impl" is checked, mirroring print_arg_str_safe's CT_SUM arm (the
 * sum-dispatch twin of this same idea): "protocol/sum dispatch = all impls".
 * An OVER-CAP or EMPTY impl set (VELO_CG_MAX_PROTO_IMPLS; empty covers a
 * protocol receiver dispatching a slot nothing in @p cg's program actually
 * provides, which cannot happen for a checked program but costs nothing to
 * refuse) is an escape — an open or unresolvable target set cannot be proven
 * closed. Likewise an unresolvable non-protocol method (callee_method_decl
 * returns NULL for a builtin string/list/set method call, which reaches this
 * same receiver-is-nm shape through the ATTR callee but is never a user
 * method) is an escape, unchanged from before this widening. */
static bool
receiver_call_consumes_binding_safely(const cg_t *cg,
                                      const velo_ast_node_t *call,
                                      const velo_ast_node_t **seen, int nseen)
{
    const velo_ast_node_t *recv = call->a->a; /* == nm, by construction */
    if (ctype_of(recv) == CT_PROTOCOL) {
        const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
        const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
        size_t nimpl =
            proto_dispatch_impls(cg, call, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
        if (nimpl == 0 || nimpl > VELO_CG_MAX_PROTO_IMPLS) {
            return false;
        }
        for (size_t i = 0; i < nimpl; i++) {
            cg_ctype_t rt = task_ret_ctype(cg, mds[i]);
            if ((!binding_ct_is_word(rt) && rt != CT_VOID) ||
                mds[i]->items.count == 0 ||
                !callee_param_safe(cg, mds[i], mds[i]->items.items[0]->text,
                                   mds[i]->items.items[0]->text_len, seen,
                                   nseen)) {
                return false;
            }
        }
        return true;
    }
    const velo_ast_node_t *md = callee_method_decl(cg, call);
    if (md == NULL || md->items.count == 0) {
        return false;
    }
    cg_ctype_t rt = task_ret_ctype(cg, md);
    if (!binding_ct_is_word(rt) && rt != CT_VOID) {
        return false;
    }
    return callee_param_safe(cg, md, md->items.items[0]->text,
                             md->items.items[0]->text_len, seen, nseen);
}

/* The interprocedural rule: `f(nm)` consumes nm iff f cannot leak the pointer
 * anywhere that outlives the call. With no globals, a deep-copying send/spawn,
 * and locals that die with the callee, the only outward channels are (a) the
 * return value — so it must be a word (or None, which returns nothing at
 * all); (b) ANOTHER by-ref parameter the callee could store nm into
 * (`f(nm, holder)` doing `holder.field = nm`) — so every param whose argument
 * is not nm itself must be a word; and (c) anything the callee's OWN BODY
 * reaches — a (transitive) @extern call — bounded per call site by
 * callee_param_safe (option A): it recurses into f's own body
 * under f's own parameter name for the parameter receiving nm, rather than
 * requiring the whole program's externs closed. @p seen/@p nseen thread the
 * visited stack through that recursion (see binding_value_escapes's forward
 * declaration doc comment). */
static bool
call_consumes_binding_safely(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *call, const char *nm,
                             uint32_t nl, const velo_ast_node_t **seen,
                             int nseen)
{
    const velo_ast_node_t *callee = callee_task_decl(cg, mod, call);
    if (callee == NULL || call->items.count != callee->items.count) {
        return false; /* unresolvable callee = escape */
    }
    cg_ctype_t rt = task_ret_ctype(cg, callee);
    if (!binding_ct_is_word(rt) && rt != CT_VOID) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *param = callee->items.items[i];
        if (node_is_ident_named(call->items.items[i], nm, nl)) {
            /* The nm position itself is by-ref by construction — safe only if
             * f's OWN body, under f's own name for this parameter, proves it
             * does not leak. */
            if (!callee_param_safe(cg, callee, param->text, param->text_len,
                                   seen, nseen)) {
                return false;
            }
            continue;
        }
        if (!binding_ct_is_word(param_ctype(cg, param))) {
            return false;
        }
    }
    return true;
}

/* `spawn f(..., nm, ...)` consumes nm only where the spawn actually
 * DEEP-COPIES it: a by-ref param whose arg is snapshotted into a region
 * (param_needs_arg_region — the one source of truth for that set). A str
 * param is the trap this guards: the spawn SHARES the parent's str pointer
 * ("immutable, so sharing is safe" — true for pool regions that live to
 * terminate, false once a slot reclaims early), and a coroutine extern
 * likewise passes the raw bytes pointer. Both fall out naturally:
 * param_needs_arg_region is false for a shared str, and a coroutine extern
 * is declined outright. */
static bool
spawn_consumes_binding_safely(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *spawn, const char *nm,
                              uint32_t nl)
{
    const velo_ast_node_t *call = spawn->a;
    if (call == NULL || call->kind != VELO_AST_CALL) {
        return false;
    }
    const velo_ast_node_t *child = spawn_target_decl(cg, mod, spawn);
    if (child == NULL || child->b == NULL ||
        velo_lang_meta_is_coroutine_extern(child) ||
        call->items.count != child->items.count) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        if (node_is_ident_named(call->items.items[i], nm, nl) &&
            !param_needs_arg_region(cg, child->items.items[i])) {
            return false;
        }
    }
    return true;
}

struct bve_ctx {
    const cg_t *cg;
    uint16_t mod;
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t **seen;
    int nseen;
};

static cg_spine_memo_t g_bve_memo;

static bool
bve_spine_step(const velo_ast_node_t *n, void *ctx)
{
    const struct bve_ctx *c = ctx;
    return binding_value_escapes(c->cg, c->mod, n, c->nm, c->nl, c->seen,
                                 c->nseen);
}

static bool
bve_memo_for(const velo_ast_node_t *n, const struct bve_ctx *c)
{
    const struct bve_ctx *k = g_bve_memo.key;
    return cg_spine_hit(&g_bve_memo, n) && k->cg == c->cg && k->mod == c->mod &&
           k->nm == c->nm && k->nl == c->nl && k->seen == c->seen &&
           k->nseen == c->nseen;
}

/* True if any use of @p nm under @p n can leak a pointer into nm's region past
 * the next re-adopt. Parent-first: each composite shape consumes the ident
 * children it can prove safe and recurses into the rest; an ident that reaches
 * the top of the walk arrived in a context no safe shape claimed — escape.
 * @p seen/@p nseen carry the interprocedural visited stack (see this
 * function's forward declaration above), unchanged by every arm below EXCEPT
 * where a call recurses into ANOTHER declaration's own body — callee_param_
 * safe is the only place that extends it. */
static bool
binding_value_escapes(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                      const char *nm, uint32_t nl, const velo_ast_node_t **seen,
                      int nseen)
{
    if (n == NULL) {
        return false;
    }
    struct bve_ctx c = {cg, mod, nm, nl, seen, nseen};
    if (bve_memo_for(n, &c)) {
        return g_bve_memo.value;
    }
    if (velo_ast_is_chain(n) && !bve_memo_for(n->a, &c)) {
        return cg_spine_eval(&g_bve_memo, n, bve_spine_step, &c);
    }
    if (node_is_ident_named(n, nm, nl)) {
        return true;
    }
    switch (n->kind) {
    case VELO_AST_ATTR:
        if (node_is_ident_named(n->a, nm, nl)) {
            /* nm.field: reading a word-sized field copies it out; any other
             * field hands out a pointer into the region. (A method call's
             * callee never reaches this arm — the CALL case below rejects
             * it first.) */
            return !binding_ct_is_word(ctype_of(n));
        }
        break;
    case VELO_AST_BINARY:
        if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) {
            /* nm == None / nm != None: a pure presence test. */
            if (node_is_ident_named(n->a, nm, nl) && n->b != NULL &&
                n->b->kind == VELO_AST_NONE) {
                return false;
            }
            if (node_is_ident_named(n->b, nm, nl) && n->a != NULL &&
                n->a->kind == VELO_AST_NONE) {
                return false;
            }
        }
        break;
    case VELO_AST_ASSIGN:
        if (n->op == VELO_TOK_ASSIGN && node_is_ident_named(n->a, nm, nl)) {
            /* `nm = <rhs>` KILLS the binding — a write, not a use of the
             * region value (augmented ops read it; they fall through). */
            return binding_value_escapes(cg, mod, n->b, nm, nl, seen, nseen);
        }
        break;
    case VELO_AST_SPAWN: {
        /* A SPAWN owns its whole call subtree HERE, both outcomes: falling
         * through to the generic walk would hand the inner CALL node to the
         * CALL case below, whose interprocedural rule is sound only for a
         * SYNCHRONOUS callee (it dies before the next statement) — a spawned
         * child runs concurrently and holds a SHARED str arg pointer until
         * the drain-join, across any re-adopt in between. */
        /* The `priority <expr>` band is an ordinary expression evaluated in
         * the OWNER before the child exists, so it escapes nothing a call
         * argument would not — but it is a subtree of this node, and a walker
         * that skips a subtree is only correct until the subtree can hold
         * something. Walk it explicitly rather than by omission. */
        if (n->b != NULL &&
            binding_value_escapes(cg, mod, n->b, nm, nl, seen, nseen)) {
            return true;
        }
        const velo_ast_node_t *call = n->a;
        if (call == NULL || call->kind != VELO_AST_CALL) {
            break;
        }
        bool copies = spawn_consumes_binding_safely(cg, mod, n, nm, nl);
        for (size_t i = 0; i < call->items.count; i++) {
            const velo_ast_node_t *arg = call->items.items[i];
            if (node_is_ident_named(arg, nm, nl)) {
                if (!copies) {
                    return true; /* handed over by POINTER, not deep copy */
                }
                continue;
            }
            if (binding_value_escapes(cg, mod, arg, nm, nl, seen, nseen)) {
                return true;
            }
        }
        return binding_value_escapes(cg, mod, call->a, nm, nl, seen, nseen);
    }
    case VELO_AST_CALL: {
        /* A method call on nm (`nm.m(...)`) runs user code with the region
         * value as self — checked (and, unlike every other arm below, fully
         * resolved) BEFORE the ATTR arm above could bless a word-returning
         * method as a field read: receiver_call_consumes_binding_safely
         * recurses into every runtime target's OWN body (one for a concrete
         * struct method, every satisfying impl for a protocol dispatch —
         * option A), so this returns on BOTH outcomes rather than
         * falling into the generic per-arg walk below, which does not know
         * how to re-examine an ATTR receiver it has already ruled on. */
        if (n->a != NULL && n->a->kind == VELO_AST_ATTR &&
            node_is_ident_named(n->a->a, nm, nl)) {
            if (!receiver_call_consumes_binding_safely(cg, n, seen, nseen)) {
                return true;
            }
            for (size_t i = 0; i < n->items.count; i++) {
                if (binding_value_escapes(cg, mod, n->items.items[i], nm, nl,
                                          seen, nseen)) {
                    return true;
                }
            }
            return false; /* the receiver ATTR (n->a) IS nm; nothing else to
                           * walk there */
        }
        /* The consuming calls: len() reads a header word; send() where the
         * element actually DEEP-COPIES into a fresh region — keyed on the
         * emitter's own classifier (byref_copy_kind with the send's
         * copy_str=true, which dups even a str — unlike a spawn arg), so the
         * arm cannot outlive a change to what a send copies; print() renders
         * bytes and retains nothing itself, but a struct or sum argument
         * runs a `__str__` — user code — so a print consumption is verified
         * PER ARGUMENT below (print_arg_str_safe), not by a blanket program-
         * wide bound; a user call under the interprocedural rule above
         * (call_consumes_binding_safely, which now recurses into the
         * callee's own body — option A). */
        bool send_copies = false;
        /* An ask's request and a reply's answer are copied exactly as a
         * send's value is — keyed on THEIR payload type. */
        if ((chan_call_named(n, "send", 4) || node_is_chan_ask(n) ||
             node_is_chan_reply(n)) &&
            (n->items.count == 2 || node_is_chan_ask(n)) &&
            ctype_of(n->items.items[0]) == CT_CHAN) {
            const struct velo_lang_type *et = chan_op_payload_type(n);
            cg_ctype_t ect = ctype_of_type(et);
            /* the same cell chan_elem_crosses_boundary_ok's
             * gate reads (codegen_cross.c), consulted here only for its
             * MECHANISM — an element this escape walk never admits as a
             * send target never reaches this arm to begin with. */
            cg_cross_ctx_t ctx = {.ct = ect, .t = et};
            send_copies = cg_crossing(cg, VELO_LANG_CROSS_CHAN_ELEM,
                                      cg_cross_classify(ect, et), &ctx)
                              .copy != ARG_COPY_NONE;
        }
        bool is_print = call_is_print(cg, mod, n);
        bool consumes =
            call_is(n, VELO_AST_CALL_BUILTIN_LEN) || send_copies || is_print ||
            (call_is(n, VELO_AST_CALL_USER_TASK) &&
             call_consumes_binding_safely(cg, mod, n, nm, nl, seen, nseen));
        if (consumes) {
            for (size_t i = 0; i < n->items.count; i++) {
                const velo_ast_node_t *arg = n->items.items[i];
                if (node_is_ident_named(arg, nm, nl)) {
                    if (is_print && !print_arg_str_safe(cg, arg, seen, nseen)) {
                        return true;
                    }
                    continue;
                }
                if (binding_value_escapes(cg, mod, arg, nm, nl, seen, nseen)) {
                    return true;
                }
            }
            return binding_value_escapes(cg, mod, n->a, nm, nl, seen, nseen);
        }
        break;
    }
    default:
        break;
    }
    return binding_escapes_children(cg, mod, n, nm, nl, seen, nseen);
}

/* ---- The single-take rule for the per-binding slot --------
 *
 * A future may be awaited more than once, and every read after the first
 * answers the SAME value — the VM caches its first copy in the cell, and the
 * native read takes the region from the cell exactly once
 * (velo_future_take_region, emit_await_region_read): a re-read takes NULL and
 * its value points into the region the FIRST read took. That makes the first
 * reader's region a SHARED one, and a per-binding slot is unsound over a
 * shared region in both directions: a slot that took it destroys it at its
 * next re-adopt (or a re-read binding's value dangles), and a slot binding
 * that re-reads destroys its own previous region — which, for a future
 * awaited again on the next loop pass, is the very region the new value
 * points into. So a binding gets a slot only if every future it reads is
 * provably taken ONCE per mint; anything this cannot prove keeps the pool
 * path (freed at terminate — a bounded leak, never a use-after-free).
 *
 * A SIBLING CENSUS lives in codegen_async_await.c (future_slot_census /
 * future_awaits_mint_paired, behind the future-cell recycle). They differ on
 * purpose — that one excludes `select` and demands one await per mint; this
 * one admits a select arm and demands exactly one read — but a fix to how a
 * mint pairs with its read belongs in both. */

/* Is @p st a DIRECT take of the future named (@p nm,@p nl) — a binding
 * statement whose value is `await <nm>` (LET, ASSIGN, or the compound
 * form), or a `select` with a case arm on <nm>? The two shapes whose read
 * runs exactly once per execution of the statement list holding them. */
static bool
stmt_takes_future_directly(const velo_ast_node_t *st, const char *nm,
                           uint32_t nl)
{
    if (st == NULL) {
        return false;
    }
    if ((st->kind == VELO_AST_LET || st->kind == VELO_AST_ASSIGN) &&
        st->b != NULL && st->b->kind == VELO_AST_AWAIT &&
        node_is_ident_named(st->b->a, nm, nl)) {
        return true;
    }
    if (st->kind == VELO_AST_SELECT) {
        for (size_t i = 0; i < st->items.count; i++) {
            const velo_ast_node_t *arm = st->items.items[i];
            if (arm != NULL && arm->kind == VELO_AST_CASE &&
                node_is_ident_named(arm->a, nm, nl)) {
                return true;
            }
        }
    }
    return false;
}

/* Is @p st a spawn-bind of the future named (@p nm,@p nl) — `nm = spawn …`
 * as a LET (name in the node's text) or a plain ASSIGN (name in an IDENT)? */
static bool
stmt_mints_future(const velo_ast_node_t *st, const char *nm, uint32_t nl)
{
    if (st == NULL || st->b == NULL || st->b->kind != VELO_AST_SPAWN) {
        return false;
    }
    if (st->kind == VELO_AST_LET) {
        return st->text_len == nl && st->text != NULL &&
               memcmp(st->text, nm, nl) == 0;
    }
    return st->kind == VELO_AST_ASSIGN && node_is_ident_named(st->a, nm, nl);
}

/* The census future_taken_once compares: every READ of the future (an await
 * operand anywhere — binding, expression or match subject — and a select case
 * arm's future), every ASSIGN-form mint (the one mint spelling that carries
 * the name as an IDENT, so it is the one count_ident_mentions also sees), and
 * every IDENT spelled (@p nm,@p nl) at all. Over-counts (a shadow, a same-
 * spelled field) only DECLINE a slot. */
typedef struct future_take_census {
    int takes;
    int ident_mints;
    int idents;
} future_take_census_t;

typedef struct {
    const char *nm;
    uint32_t nl;
    future_take_census_t *c;
} future_take_census_q_t;

static velo_ast_visit_t
future_take_census_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *nm = ((future_take_census_q_t *)ctx)->nm;
    uint32_t nl = ((future_take_census_q_t *)ctx)->nl;
    future_take_census_t *c = ((future_take_census_q_t *)ctx)->c;
    if (n->kind == VELO_AST_IDENT && node_is_ident_named(n, nm, nl)) {
        c->idents++;
    }
    if (n->kind == VELO_AST_AWAIT && node_is_ident_named(n->a, nm, nl)) {
        c->takes++;
    }
    if (n->kind == VELO_AST_CASE && node_is_ident_named(n->a, nm, nl)) {
        c->takes++; /* a select case arm on the future (a match CASE's `a` is
                     * a pattern, never a bare future name it awaits — and an
                     * over-count only declines) */
    }
    if (n->kind == VELO_AST_ASSIGN && stmt_mints_future(n, nm, nl)) {
        c->ident_mints++;
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
future_take_census(const velo_ast_node_t *n, const char *nm, uint32_t nl,
                   future_take_census_t *c)
{
    future_take_census_q_t q = {nm, nl, c};
    (void)velo_ast_visit(n, future_take_census_visit, &q);
}

typedef struct {
    const char *nm;
    uint32_t nl;
} future_name_q_t;

static velo_ast_visit_t
future_take_paired_visit(const velo_ast_node_t *n, void *ctx)
{
    const future_name_q_t *q = ctx;
    bool minted = false;
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *st = n->items.items[i];
        if (stmt_mints_future(st, q->nm, q->nl)) {
            minted = true;
        } else if (minted && stmt_takes_future_directly(st, q->nm, q->nl)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Is there a statement list under @p n holding a DIRECT take of the future
 * (@p nm,@p nl) preceded, in that same list, by a mint of it? With exactly one
 * read in the whole body, that read then runs once per execution of the list,
 * each time right after its own fresh mint — a loop pass re-mints before it
 * re-reads. */
static bool
future_take_paired_with_mint(const velo_ast_node_t *n, const char *nm,
                             uint32_t nl)
{
    future_name_q_t q = {nm, nl};
    return velo_ast_visit(n, future_take_paired_visit, &q);
}

/* True when the future that @p fut names is read at most ONCE per mint in
 * @p task, so the region its read takes is that reader's alone. An INLINE
 * `await spawn …` is fresh by construction (its future has no name to read
 * again). A named future qualifies only with exactly ONE read in the whole
 * body, no mention but its mints and that read (a future handed anywhere else
 * could be read there), and that read paired with a mint earlier in its own
 * statement list (future_take_paired_with_mint). Anything else — a second
 * await, a loop re-reading an outer future, a select arm on a future also
 * awaited — is refused. */
static bool
future_taken_once(const velo_ast_node_t *task, const velo_ast_node_t *fut)
{
    if (fut == NULL) {
        return false;
    }
    if (fut->kind == VELO_AST_SPAWN) {
        return true;
    }
    if (fut->kind != VELO_AST_IDENT || fut->text == NULL) {
        return false;
    }
    future_take_census_t c = {0};
    future_take_census(task->b, fut->text, fut->text_len, &c);
    return c.takes == 1 && c.idents == c.ident_mints + 1 &&
           future_take_paired_with_mint(task->b, fut->text, fut->text_len);
}

typedef struct {
    const velo_ast_node_t *task;
    const char *nm;
    uint32_t nl;
} reads_once_q_t;

static velo_ast_visit_t
binding_reads_futures_once_visit(const velo_ast_node_t *n, void *ctx)
{
    const reads_once_q_t *q = ctx;
    const char *nm = q->nm;
    uint32_t nl = q->nl;
    if (n->b != NULL && n->b->kind == VELO_AST_AWAIT &&
        ((n->kind == VELO_AST_LET && n->text_len == nl && n->text != NULL &&
          memcmp(n->text, nm, nl) == 0) ||
         (n->kind == VELO_AST_ASSIGN && node_is_ident_named(n->a, nm, nl))) &&
        !future_taken_once(q->task, n->b->a)) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_SELECT) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm != NULL && arm->kind == VELO_AST_CASE &&
                arm->text_len == nl && arm->text != NULL &&
                memcmp(arm->text, nm, nl) == 0 &&
                !future_taken_once(q->task, arm->a)) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does EVERY future the binding (@p nm,@p nl) is read from — each
 * `nm = await <f>` and each select case capturing `nm` — pass
 * future_taken_once? A recv bind reads a channel, not a future, and is not a
 * site here. */
static bool
binding_reads_futures_once(const velo_ast_node_t *task,
                           const velo_ast_node_t *n, const char *nm,
                           uint32_t nl)
{
    reads_once_q_t q = {task, nm, nl};
    return !velo_ast_visit(n, binding_reads_futures_once_visit, &q);
}

/* A candidate adopt binding: add @p nm to @p out iff its value is by-ref and
 * no use in the task body escapes. Names, not sites: every adopt site of one
 * name shares one slot, so the gate is evaluated once per name over the WHOLE
 * body. A name local_add DROPS (its grow is best-effort) FAILS the program:
 * the struct and run emitters each recompute this set, and a name lost in
 * one pass but kept in the other would emit an assignment to an undeclared
 * field — a decline is the safe shape for an out-of-memory compile. */
static void
collect_slot_candidate(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                       const char *nm, uint32_t nl, bool byref,
                       local_set_t *out)
{
    if (!byref || nl == 0 || local_seen(out, nm, nl)) {
        return;
    }
    /* Seed the visited stack with @p task itself: a call chain that loops
     * back into the SAME task this binding lives in (direct or, through a
     * helper, indirect self-recursion passing nm along) is exactly the cycle
     * callee_param_safe's own doc comment treats as an escape, and seeding
     * here catches it at the first hop rather than the second. */
    const velo_ast_node_t *seen[1] = {task};
    if (binding_value_escapes(cg, mod, task->b, nm, nl, seen, 1)) {
        return;
    }
    /* a binding that reads a future some other read also takes
     * from would share that read's region — never slot it (see
     * future_taken_once). */
    if (!binding_reads_futures_once(task, task->b, nm, nl)) {
        return;
    }
    local_add(out, nm, nl);
    if (!local_seen(out, nm, nl)) {
        cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                "out of memory collecting region-slot bindings");
    }
}

typedef struct {
    cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *task;
    local_set_t *out;
} collect_region_slot_walk_q_t;

static velo_ast_visit_t
collect_region_slot_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    cg_t *cg = ((collect_region_slot_walk_q_t *)ctx)->cg;
    uint16_t mod = ((collect_region_slot_walk_q_t *)ctx)->mod;
    const velo_ast_node_t *task = ((collect_region_slot_walk_q_t *)ctx)->task;
    local_set_t *out = ((collect_region_slot_walk_q_t *)ctx)->out;
    /* The three adopt-binding shapes, mirroring their emitters' by-ref
     * classification exactly: an await bind and a select capture classify by
     * the type of the frame member the binding writes (cg_frame_bind_type,
     * as emit_async_await_park_into / the select capture do -- * a name retyped
     * across the task is classified per binding, never by its first type), a
     * recv bind by the recv call's ctype (as emit_async_recv_loop does). One
     * slot per NAME still: every adopt of the name, at whichever member,
     * re-adopts into it, and the previous region dies then -- sound across
     * identities too, because a read sees only the identity of the binding that
     * reaches it (the checker's flow typing), so no member still reads the
     * region a later adopt of the same name replaced, and binding_value_escapes
     * vets every use of the name, at every member. A union / tuple member is
     * never classified by-ref here, but once a by-ref member earns the name its
     * slot, that member's adopts go through the slot too (the emitters test the
     * name); any read of it escapes the name, so it does so only while unread.
     */
    const char *nm = NULL;
    uint32_t nl = 0;
    if (n->kind == VELO_AST_LET) {
        nm = n->text;
        nl = n->text_len;
    } else if (n->kind == VELO_AST_ASSIGN && n->a != NULL &&
               n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN) {
        nm = n->a->text;
        nl = n->a->text_len;
    }
    if (nm != NULL && n->b != NULL &&
        (n->b->kind == VELO_AST_AWAIT || stmt_is_recv_bind(n))) {
        bool proto = false;
        bool byref;
        if (n->b->kind == VELO_AST_AWAIT) {
            const velo_ast_node_t *sdecl = NULL;
            const struct velo_lang_type *ltype = NULL;
            byref = boundary_value_is_byref(
                cg_frame_bind_type(cg, mod, task, n, nm, nl, &sdecl, &ltype),
                &proto);
        } else {
            byref = chan_payload_keeps_region(ctype_of(n->b));
        }
        collect_slot_candidate(cg, mod, task, nm, nl, byref, out);
    }
    if (node_is_chan_for(n)) {
        /* `for x in ch` adopts each element's region into the
         * loop var, a recv bind's twin -- classified by the element's ctype
         * as emit_async_recv_park_into does. */
        collect_slot_candidate(cg, mod, task, n->text, n->text_len,
                               chan_for_elem_byref(n), out);
    }
    if (n->kind == VELO_AST_SELECT) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm->kind == VELO_AST_RECV_ARM && arm->text_len != 0) {
                /* `case v = recv(ch):`, a recv bind's twin */
                collect_slot_candidate(cg, mod, task, arm->text, arm->text_len,
                                       chan_payload_keeps_region(ctype_of_type(
                                           select_case_bound_type(arm))),
                                       out);
                continue;
            }
            if (arm->kind != VELO_AST_CASE || arm->text_len == 0) {
                continue;
            }
            const velo_ast_node_t *sdecl = NULL;
            const struct velo_lang_type *ltype = NULL;
            bool proto = false;
            bool byref = boundary_value_is_byref(
                cg_frame_bind_type(cg, mod, task, arm, arm->text, arm->text_len,
                                   &sdecl, &ltype),
                &proto);
            collect_slot_candidate(cg, mod, task, arm->text, arm->text_len,
                                   byref, out);
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
collect_region_slot_walk(cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                         const velo_ast_node_t *n, local_set_t *out)
{
    collect_region_slot_walk_q_t q = {cg, mod, task, out};
    (void)velo_ast_visit(n, collect_region_slot_walk_visit, &q);
}

/* The names of @p task's by-ref await/select/recv bindings whose region can
 * live in a per-binding slot (reclaimed at each re-adopt) instead of the
 * velo__regions pool. Called by BOTH the struct emitter (declare the fields)
 * and the run emitter (stash the set on cg->region_slots for the adopt sites
 * + destroy the fields at terminate); computing the same set from the same
 * inputs is what keeps them agreeing. The one nondeterminism between the two
 * passes — a local_add allocation failure — FAILS the program instead of
 * shrinking the set (collect_slot_candidate), because the pool fallback only
 * degrades safely when both passes agree on it. */
void
collect_region_slot_bindings(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task, local_set_t *out)
{
    /* A frame borrower needs no special case: a store through the borrow
     * mentions the binding, and an unclaimed mention escapes
     * (binding_value_escapes). */
    if (task->b == NULL) {
        return;
    }
    collect_region_slot_walk(cg, mod, task, task->b, out);
}

typedef struct {
    cg_t *cg;
    const velo_ast_node_t *task;
    local_set_t *out;
} chan_hold_walk_q_t;

static void
chan_hold_candidate(chan_hold_walk_q_t *q, const char *nm, uint32_t nl)
{
    if (nl == 0 || local_seen(q->out, nm, nl) ||
        !velo_lang_chan_binding_releases(q->task, nm, nl)) {
        return;
    }
    local_add(q->out, nm, nl);
    if (!local_seen(q->out, nm, nl)) {
        cg_fail(q->cg, q->task, VELO_CG_UNSUPPORTED,
                "out of memory collecting channel-hold bindings");
    }
}

static velo_ast_visit_t
chan_hold_walk_visit(const velo_ast_node_t *n, void *ctx)
{
    chan_hold_walk_q_t *q = ctx;
    /* The adopt sites of a channel ELEMENT (emit_async_recv_park_into's
     * counted arm): a recv bind and a `for x in ch`; and the mint binds. */
    if (stmt_is_recv_bind(n) && chan_payload_is_counted(ctype_of(n->b))) {
        if (n->kind == VELO_AST_LET) {
            chan_hold_candidate(q, n->text, n->text_len);
        } else if (n->op == VELO_TOK_ASSIGN) {
            chan_hold_candidate(q, n->a->text, n->a->text_len);
        }
    }
    if (node_is_chan_for(n) &&
        chan_payload_is_counted(ctype_of_type(chan_for_elem_type(n)))) {
        chan_hold_candidate(q, n->text, n->text_len);
    }
    /* A `Chan()` mint bound to a name (lower_chan_mint_bind). */
    if (n->b != NULL && chan_call_named(n->b, "Chan", 4)) {
        if (n->kind == VELO_AST_LET) {
            chan_hold_candidate(q, n->text, n->text_len);
        } else if (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
                   n->a != NULL && n->a->kind == VELO_AST_IDENT) {
            chan_hold_candidate(q, n->a->text, n->a->text_len);
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref collect_chan_hold_bindings (codegen_gate_internal.h). */
void
collect_chan_hold_bindings(cg_t *cg, const velo_ast_node_t *task,
                           local_set_t *out)
{
    if (task->b == NULL) {
        return;
    }
    chan_hold_walk_q_t q = {cg, task, out};
    (void)velo_ast_visit(task->b, chan_hold_walk_visit, &q);
}
