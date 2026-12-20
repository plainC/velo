/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* THE CROSSING TABLE: one function, cg_crossing, answering
 * "how does a value of this TYPE CLASS cross this EDGE (kind of task/Domain
 * boundary)" for every gate that admits a crossing and every emitter that
 * performs one. Full design and the asymmetry census: docs/crossing-table-
 * design.md.
 *
 * Every cell here encodes what its edge's caller needs -- an asymmetry
 * between two edges (E6 declining a struct/container that E5 admits; E1
 * sharing a string that E5/E6/E7 copy; E7 not giving struct an extern-handle
 * special case the way E1/E5 do) is kept as two different cell bodies, never
 * quietly unified. Widening a cell is one pinned change per cell.
 *
 * The `req` column (velo_lang_cross_req_t) is LIVE: an E2/E3 cell's
 * SHARE/COPY/BORROW answer may depend on a proof (read-only use, a direct field
 * write and nothing more, no further spawn) that the CALLER checks through
 * cg_cross_req_ok (codegen_classify_call.c) -- the table itself never performs
 * the AST walk a proof needs (see that dispatcher's own doc in
 * codegen_classify_internal.h).
 *
 * The MODE and REQ columns live below codegen, in crossing.c, where the
 * checker (mark_moved_spawn_args reads E1's CHECKER_MOVE,
 * chan_elem_boundary_ok E7's REFUSE) and the VM (the spawn snapshot, the
 * channel envelope) read the same cells. Every answer here starts from that
 * cell (cg_crossing_edge: a REFUSE cell declines before any native test;
 * cross_admit realizes an admitted one); what stays in this file is the
 * native half -- the projection of the ctype-keyed class onto the semantic
 * one (cg_cross_row), the MECHANISM (arg_copy_kind_t, byref_copy_kind)
 * and the native capability DECLINEs (a shape the C backend cannot copy,
 * an edge with no native form for a class the cell admits). A mechanism
 * that overrides a cell (an `@extern` handle shares with no proof; a
 * non-copyable struct borrows on E2) says so where it does.
 *
 * Each edge's handler below is a `switch (cls)` with NO `default:` (the
 * -Werror=switch pattern, src/CMakeLists.txt): a new
 * cg_cross_class_t value becomes a compile error in every one of these
 * handlers at once, rather than a cell that silently falls through to
 * whatever the switch's last case happened to be. cg_crossing's own
 * `switch (edge)` is the same shape one level up. */

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/type.h"

/* The spawn-argument funnel message (native_spawn_ok, XG3): one message for
 * "no crossing form at all" and "the shape is not boundary-copyable", pinned
 * verbatim by tests/system/run_tests.py's why_not_native_spawn_arg_boundary
 * row and the census (docs/reports/declines-baseline.json). */
static const char *const CG_CROSS_SPAWN_FUNNEL =
    "this spawn argument does not cross the task boundary natively (no "
    "crossing form for its type, or its shape is not boundary-copyable)";

/* The await-result funnel message (domain_await_ok's final disjunction),
 * pinned verbatim by the same test file's why_not_native_await_boundary_kept
 * row. */
static const char *const CG_CROSS_AWAIT_FUNNEL =
    "this `await` result type does not cross the task boundary";

/* The select-capture funnel message (native_select_ok's one capture-boundary
 * decline, unchanged since no test or census row names it more narrowly per
 * class). */
static const char *const CG_CROSS_SELECT_FUNNEL =
    "this `select` case's future element type does not cross the capture "
    "boundary";

/* The `.deepcopy()` funnel message: the receiver's shape has no
 * native deep copy (the E1 copy machinery this edge reuses does not cover
 * it), so the program runs on the VM. */
static const char *const CG_CROSS_DEEPCOPY_FUNNEL =
    "x.deepcopy() of a value with no native deep copy (its shape is not one "
    "the task-crossing copy covers)";

/* Which by-reference deep copy a value of ctype @p ct / static type @p t
 * needs once a cell has already decided COPY — the ONE classifier the
 * spawn-argument edge (E1, copy_str=false: a str may be SHARED, the parent
 * outliving the joined child) and the channel-element edge (E7,
 * copy_str=true: a channel value may outlive its sender) both read, with
 * copy_str as the one column difference between them. Moved here from its
 * old home beside param_arg_copy_kind (codegen_async_spawn.c) when E1/E7
 * stopped calling it directly and started reading it only through this table's
 * cells; kept `static` since those are its only two readers now. */
static arg_copy_kind_t
byref_copy_kind(cg_ctype_t ct, const struct velo_lang_type *t, bool copy_str)
{
    if (ct == CT_STRING) {
        return copy_str ? ARG_COPY_STR : ARG_COPY_NONE;
    }
    if (ct == CT_STRUCT) {
        if (struct_is_extern_handle(nominal_decl(t))) {
            /* An `@extern` handle: a bare C-owned pointer, shared by value —
             * the VM shares the same pointer, so there is nothing to copy.
             * ONE predicate with the sync-call-to-async ARG fence
             * (call_to_async_ok), which
             * admits a handle BECAUSE this arm does not copy it. */
            return ARG_COPY_NONE;
        }
        return ARG_COPY_STRUCT;
    }
    if (ct == CT_SUM || ct == CT_PROTOCOL) {
        return ARG_COPY_CGPROTO;
    }
    if (ct == CT_TUPLE) {
        /* By value, but a str position borrows arena memory — the per-shape
         * _copy re-mints it into the crossing region. */
        return ARG_COPY_TUPLE;
    }
    if (ct == CT_FUNC) {
        /* A function value: its record, re-minted in the
         * crossing region through the per-signature dispatcher
         * velo_cgclosure_copy_<m>, which reads the per-lambda copy off the
         * record's layout word (a capture-less static record is shared). */
        return ARG_COPY_CLOSURE;
    }
    if (type_crosses_by_aligned_copy(t)) {
        /* Array/Tensor: the descriptor AND its aligned storage
         * block are rebuilt in the region — a VIEW materialized, not a
         * pointer copy, since the source block dies with the arena it came
         * from. The one Array crossing that must NOT be copied — a
         * parallel-for child's shared result buffer — is a property of the
         * EDGE (VELO_LANG_CROSS_PFOR_BUFFER), never reached through this
         * helper. */
        return ARG_COPY_ARRAY;
    }
    if (ct == CT_LIST_I64 || ct == CT_SET_I64 || ct == CT_SET_STR ||
        ct == CT_SET_STRUCT || ct == CT_DICT_SI || ct == CT_DICT_II) {
        if (container_elem_struct_of(t) != NULL) {
            return ARG_COPY_CONTAINER_REC;
        }
        if (container_elem_is_fn(t)) {
            /* A List / Dict of function values: the
             * per-signature element dup, never the raw slot dup
             * container_dup_fn would name for a pointer-sized element. */
            return ARG_COPY_CONTAINER_FN;
        }
        if (container_dup_fn(ct, container_elem_ctype_of(t)) != NULL) {
            return ARG_COPY_CONTAINER_DUP;
        }
    }
    return ARG_COPY_NONE;
}

/* A List / Dict whose elements (values) are handles (ct_is_handle). */
static bool
container_holds_handles(cg_ctype_t ct, const struct velo_lang_type *t)
{
    if (t == NULL || t->elem == NULL) {
        return false;
    }
    if (ct != CT_LIST_I64 && ct != CT_DICT_SI && ct != CT_DICT_II) {
        return false;
    }
    return ct_is_handle(ctype_of_type(tsubst_resolve(t->elem)));
}

/* THE ONE CONTAINER COPY ADMISSION: how a List / Set / Dict
 * (static type ctx->t) is copied at a crossing in @p mode, or false when no
 * native copy exists. The flat mechanism first -- a runtime dup or a
 * container-of-struct / function / sum per-element copy
 * (container_crosses_boundary_ok + byref_copy_kind, @p copy_str the E1-vs-E7
 * column) -- then the minted copy generator (codegen_copy.c,
 * cg_copy_minted_ok) for the shapes no flat dup covers: a container of
 * containers, of str Dict values, of containers of structs (and, DEEP only,
 * of immutable leaf tuples). Read by every container cell that copies --
 * E1 / E2 / E5 / E7 (CROSSING) and `.deepcopy()` (DEEP) -- so a shape is
 * admitted, or not, the same way at all of them. */
static bool
cg_container_copy_kind(const cg_t *cg, const cg_cross_ctx_t *ctx,
                       cg_copy_mode_t mode, bool copy_str, bool handles_ok,
                       arg_copy_kind_t *kind)
{
    if (ctx->t == NULL) {
        return false;
    }
    if (container_holds_handles(ctx->ct, ctx->t)) {
        /* The slots are bare pool-owned pointers, SHARED by value (the raw
         * slot dup), so only an edge where the owning pool outlives the copy
         * may take them (@p handles_ok): an await result or a channel element
         * could outlive the pool that owns the handle. */
        if (!handles_ok) {
            /* A channel element counts each Chan slot: the minted copy,
             * not the flat dup that copies the slots raw. */
            if (cg_chan_field_counted() &&
                cg_copy_minted_ok(cg, ctx->t, mode)) {
                *kind = ARG_COPY_CONTAINER_CC;
                return true;
            }
            return false;
        }
        *kind = byref_copy_kind(ctx->ct, ctx->t, copy_str);
        return true;
    }
    if (container_crosses_boundary_ok(cg, ctx->t)) {
        *kind = byref_copy_kind(ctx->ct, ctx->t, copy_str);
        return true;
    }
    if (cg_copy_minted_ok(cg, ctx->t, mode)) {
        *kind = mode == CG_COPY_DEEP ? ARG_COPY_CONTAINER_DC
                                     : ARG_COPY_CONTAINER_CC;
        return true;
    }
    return false;
}

/* @ref cg_cross_classify (codegen_copy_internal.h). */
cg_cross_class_t
cg_cross_classify(cg_ctype_t ct, const struct velo_lang_type *t)
{
    /* a by-value `T | None` is a scalar pair: it crosses by value */
    if (ct_is_scalar(ct) || ct == CT_OPTIONAL) {
        return CG_CROSS_SCALAR;
    }
    switch (ct) {
    case CT_ENUM:
        return CG_CROSS_ENUM;
    case CT_STRING:
        return CG_CROSS_STRING;
    case CT_CHAN:
        return CG_CROSS_CHAN;
    case CT_SHARED:
    case CT_SERVED: /* a handle the minting pool owns, as a shared one */
        return CG_CROSS_SHARED;
    case CT_SOCKET:
        return CG_CROSS_SOCKET;
    case CT_FILE:
        return CG_CROSS_FILE;
    case CT_STRUCT:
        return CG_CROSS_STRUCT;
    case CT_SUM:
    case CT_PROTOCOL:
        return CG_CROSS_SUM_PROTOCOL;
    case CT_TUPLE:
        return CG_CROSS_TUPLE;
    case CT_ARRAY:
        return CG_CROSS_ARRAY;
    case CT_ERRUNION:
        return CG_CROSS_ERRUNION;
    case CT_FUNC:
        return CG_CROSS_FUNC;
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
        /* A List/Set of a sum/protocol element crosses like any other
         * boundary-copyable container (container_dup_fn's cgproto
         * arm), and so does a str- / int-keyed Dict's sum/protocol VALUE
         * (velo_cgdict_{si,ii}_proto_dup); only the
         * STRUCT-keyed dict still has no per-value dup, so only CT_DICT_STRUCT
         * classifies as the DECLINE-only DICT_CGPROTO row. */
        if (t != NULL && container_elem_is_cgproto(t) && ct == CT_DICT_STRUCT) {
            return CG_CROSS_DICT_CGPROTO;
        }
        return CG_CROSS_CONTAINER;
    default:
        return CG_CROSS_OTHER;
    }
}

/* A native cell that names no mechanism of its own: SHARE when @p k is a
 * bare pointer/value pass (ARG_COPY_NONE), COPY otherwise, no proof. Used
 * only where the native answer overrides the shared cell for a reason of
 * MECHANISM (an `@extern` handle has no copy to make, so no proof either). */
static cg_crossing_t
cross_ok(arg_copy_kind_t k)
{
    cg_crossing_t cr;
    cr.mode = k == ARG_COPY_NONE ? CG_CROSS_MODE_SHARE : CG_CROSS_MODE_COPY;
    cr.copy = k;
    cr.req = VELO_LANG_CROSS_REQ_NONE;
    cr.aliasing_preserved = k == ARG_COPY_NONE;
    cr.reason = NULL;
    cr.refused = false;
    return cr;
}

/* A native DECLINE whose cell still names a proof: E2's struct / sum /
 * container shape declines carry the cell's READ_ONLY so the caller reports
 * the proof failure first (the historical order, see cross_sync_async_arg). */
static cg_crossing_t
cross_decline_req(const char *reason, velo_lang_cross_req_t req)
{
    cg_crossing_t cr;
    cr.mode = CG_CROSS_MODE_DECLINE;
    cr.copy = ARG_COPY_NONE;
    cr.req = req;
    cr.aliasing_preserved = false;
    cr.reason = reason;
    cr.refused = false;
    return cr;
}

static cg_crossing_t
cross_decline(const char *reason)
{
    return cross_decline_req(reason, VELO_LANG_CROSS_REQ_NONE);
}

/* The SEMANTIC class (crossing.h) a native class projects onto: 1:1, except
 * that a Dict whose value is a sum/protocol is an ordinary CONTAINER there —
 * its native decline is a missing per-value dup (a mechanism), not a
 * different crossing. A switch with no `default:`. No native class maps to
 * the CHAR row: a char lowers as CT_INT, so it is SCALAR here — the CHAR
 * row differs from SCALAR only on E7/E8, which native never reaches for a
 * char (the checker refuses a `Chan[char]`).
 *
 * CG_CROSS_OTHER (a CT_RANGE, a CT_VOID, or a CT_OTHER: no native form) is
 * not one semantic row: it projects onto the row of its
 * STATIC type @p t (a future, a range, None, or a type with no native ctype
 * -- a nested container, a function-holding tuple -- whose row is its kind's
 * own), so a range / None result reads its SHARE cell and declines in the
 * edge's CG_CROSS_OTHER arm (capability), while a future reads the REFUSE
 * cell the checker owns. Every edge's CG_CROSS_OTHER arm declines with the
 * text the REFUSE path gives (cross_refuse_reason), so the projection moves
 * no decline text. A missing type, or a type parameter no substitution
 * resolves, is UNRESOLVED: native decides no type parameter. */
static velo_lang_cross_row_t
cg_cross_row(cg_cross_class_t cls, const struct velo_lang_type *t)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
        return VELO_LANG_CROSS_ROW_SCALAR;
    case CG_CROSS_ENUM:
        return VELO_LANG_CROSS_ROW_ENUM;
    case CG_CROSS_STRING:
        return VELO_LANG_CROSS_ROW_STRING;
    case CG_CROSS_CHAN:
        return VELO_LANG_CROSS_ROW_CHAN;
    case CG_CROSS_SHARED:
        return VELO_LANG_CROSS_ROW_SHARED_COLL;
    case CG_CROSS_SOCKET:
        return VELO_LANG_CROSS_ROW_SOCKET;
    case CG_CROSS_FILE:
        return VELO_LANG_CROSS_ROW_FILE;
    case CG_CROSS_STRUCT:
        return VELO_LANG_CROSS_ROW_STRUCT;
    case CG_CROSS_SUM_PROTOCOL:
        return VELO_LANG_CROSS_ROW_SUM_PROTOCOL;
    case CG_CROSS_TUPLE:
        return VELO_LANG_CROSS_ROW_TUPLE;
    case CG_CROSS_CONTAINER:
    case CG_CROSS_DICT_CGPROTO:
        return VELO_LANG_CROSS_ROW_CONTAINER;
    case CG_CROSS_ARRAY:
        return VELO_LANG_CROSS_ROW_ARRAY;
    case CG_CROSS_ERRUNION:
        return VELO_LANG_CROSS_ROW_ERRUNION;
    case CG_CROSS_FUNC:
        return VELO_LANG_CROSS_ROW_FUNC;
    case CG_CROSS_OTHER: {
        const struct velo_lang_type *rt = tsubst_resolve(t);
        if (rt == NULL || rt->kind == VELO_LT_VAR) {
            return VELO_LANG_CROSS_ROW_UNRESOLVED;
        }
        return velo_lang_cross_row_of(rt->kind);
    }
    }
    return VELO_LANG_CROSS_ROW_UNRESOLVED;
}

/* The one decline text of a FUNC cell whose signature's lambdas do not all
 * copy (fn_sig_crosses_boundary_ok), named so a --why-not-native trace tells
 * it from the edge's funnel: the value's TYPE crosses, one of its possible
 * records does not. */
static const char *const CG_CROSS_FUNC_CAPTURES =
    "a function value of this signature does not cross the task boundary "
    "natively: a lambda of that signature captures a local whose type is not "
    "boundary-copyable (a deeper nested container, a handle-holding struct)";

/* The native realization of an ADMITTED shared cell @p sem through
 * mechanism @p k: the cell's BORROW / MOVE and its proof as they are; a
 * SHARE or COPY cell reads COPY exactly when @p k is a real deep copy (for
 * a by-value or immutable object the two are one observable behaviour —
 * crossing.h). A REFUSE cell never reaches here (cg_crossing_edge declines
 * it first); answered with a decline all the same. */
static cg_crossing_t
cross_admit(velo_lang_crossing_t sem, arg_copy_kind_t k)
{
    cg_crossing_t cr = cross_ok(k);
    switch (sem.mode) {
    case VELO_LANG_CROSS_MODE_SHARE:
    case VELO_LANG_CROSS_MODE_COPY:
        break;
    case VELO_LANG_CROSS_MODE_BORROW:
        cr.mode = CG_CROSS_MODE_BORROW;
        break;
    case VELO_LANG_CROSS_MODE_MOVE:
        cr.mode = CG_CROSS_MODE_MOVE;
        break;
    case VELO_LANG_CROSS_MODE_REFUSE:
        return cross_decline(NULL);
    }
    cr.req = sem.req;
    cr.aliasing_preserved =
        cr.mode == CG_CROSS_MODE_SHARE || cr.mode == CG_CROSS_MODE_BORROW;
    return cr;
}

/* E1: `spawn task(arg, ...)` -- native_spawn_ok's argument loop + byref_
 * copy_kind(copy_str=false). The SUM_PROTOCOL cell is reached with @p ctx
 * classified from the PARAMETER's declared type, never the argument's own
 * (a struct value passed to a sum/protocol parameter stays CT_STRUCT at the
 * argument node — native_spawn_ok's own comment on this); every other class
 * is reached from the argument's own ctype/type, which agree with the
 * parameter's once the call has bound (the checker forbids widening a
 * struct/container/tuple shape at a call boundary). */
static cg_crossing_t
cross_spawn_arg(const cg_t *cg, cg_cross_class_t cls, const cg_cross_ctx_t *ctx,
                velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_ARRAY:
        return cross_admit(
            sem, byref_copy_kind(ctx->ct, ctx->t, /*copy_str=*/false));
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
        /* the cell MOVES (proof CHECKER_MOVE: the checker's
         * mark_moved_spawn_args reads the same cell and has already proved
         * the parent never reads this binding again), so
         * emit_native_spawn_arg transfers the handle's pool-array slot
         * instead of aliasing it under two independent teardowns. A move is
         * the ONLY way native carries a handle across a spawn: any other
         * answer from the cell declines. */
        if (sem.mode != VELO_LANG_CROSS_MODE_MOVE) {
            return cross_decline(CG_CROSS_SPAWN_FUNNEL);
        }
        return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
    case CG_CROSS_STRUCT:
        if (ctx->t != NULL && struct_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline(CG_CROSS_SPAWN_FUNNEL);
    case CG_CROSS_SUM_PROTOCOL:
        if (ctx->t != NULL &&
            cgproto_elem_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline(
            "a spawn argument's sum/protocol type does not cross the task "
            "boundary (an obj struct behind it is not boundary-copyable)");
    case CG_CROSS_TUPLE: {
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL && tup_cname_buf(cg, ctx->t, buf, sizeof buf) &&
            tuple_crosses_boundary_to_callee_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline(CG_CROSS_SPAWN_FUNNEL);
    }
    case CG_CROSS_CONTAINER: {
        arg_copy_kind_t kind = ARG_COPY_NONE;
        if (cg_container_copy_kind(cg, ctx, CG_COPY_CROSSING,
                                   /*copy_str=*/false, /*handles_ok=*/true,
                                   &kind)) {
            return cross_admit(sem, kind);
        }
        return cross_decline(CG_CROSS_SPAWN_FUNNEL);
    }
    case CG_CROSS_DICT_CGPROTO:
        return cross_decline("a dict of a sum/protocol type does not cross "
                             "a spawn argument boundary yet");
    case CG_CROSS_FUNC:
        /* the cell COPIES (the record of the captures, as a
         * struct's); native realizes it when every lambda of the signature
         * has boundary-copyable captures -- the record at run time may be
         * any of them. */
        if (fn_sig_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline(CG_CROSS_FUNC_CAPTURES);
    case CG_CROSS_ERRUNION:
    case CG_CROSS_OTHER:
        /* The cell SHARES (the VM hands a range handle to the child the
         * parent outlives); native has no crossing form for it. */
        return cross_decline(CG_CROSS_SPAWN_FUNNEL);
    }
    /* Unreachable: -Werror=switch proves every cg_cross_class_t value has a
     * case above. Not a `default:` -- see this file's own doc for why -- but
     * a non-void function still needs an instruction after an exhaustive
     * switch for a compiler that cannot itself see that. */
    return cross_decline(NULL);
}

/* E2: a sync-call-to-async ARGUMENT -- async_call_inputs_alias_free's
 * argument loop (codegen_classify_call.c). the first edge where the
 * `req` column is LIVE -- a cell's SHARE/COPY answer for STRUCT and
 * SUM_PROTOCOL is conditioned on VELO_LANG_CROSS_REQ_READ_ONLY, and the CALLER
 * checks that obligation through cg_cross_req_ok (codegen_classify_call.c)
 * BEFORE trusting `mode`: the historical code checked param_is_read_only FIRST,
 * unconditionally, and only then asked whether the shape itself is
 * boundary-copyable, so both cells set `.req` even on a DECLINE answer -- the
 * proof obligation is independent of whether the shape clears, exactly
 * mirroring that order (two simultaneous failures still report "beyond field
 * reads", never the shape funnel, matching async_call_inputs_alias_free's own
 * pre-table control flow).
 *
 * Classified from the ARGUMENT's own ctype/type for every class except
 * SUM_PROTOCOL, which the caller classifies from the PARAMETER's declared
 * type instead (a concrete struct widened to a sum/protocol parameter
 * keeps CT_STRUCT at the argument node) -- the identical asymmetry E1's own
 * SUM_PROTOCOL cell documents, for the identical reason.
 *
 * A Socket/File argument BORROWS: admitted unconditionally as
 * a shape, but the caller's own proof (VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN ->
 * node_spawns_with_bare_name) still gates it -- the one hazard a borrowed
 * handle cannot survive (see that walker's own doc in codegen_classify_call.c).
 * A `Chan[T]` SHARES unconditionally, no proof at all (there is only one pool
 * cell on either backend, so nothing can diverge regardless of what the callee
 * does with it).
 *
 * A List/Set/Dict argument (CG_CROSS_CONTAINER) admits via COPY, on
 * exactly the proof STRUCT already stands on: VELO_LANG_CROSS_REQ_READ_ONLY
 * (byref_copy_kind, E1's mechanism). container_param_cross_mode overrides it
 * with a BORROW in the caller's frame for a container the callee writes, or
 * one read beside a written borrow (docs/struct-borrow-crossing-design.md
 * §9 records why a borrow needs the frame). CG_CROSS_ARRAY (Tensor) is the
 * same cell through its own aligned copy; CG_CROSS_DICT_CGPROTO (a
 * struct-keyed Dict of a sum/protocol) has no copy at all, on this edge or E1.
 */
static cg_crossing_t
cross_sync_async_arg(const cg_t *cg, cg_cross_class_t cls,
                     const cg_cross_ctx_t *ctx, velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
        /* Immutable-shareable: a scalar/enum crosses by value, a str is
         * shared (the spawn region machinery never copies it here, the same
         * ARG_COPY_NONE answer E1's own STRING cell gives for copy_str=
         * false). No proof owed. */
        return cross_admit(
            sem, byref_copy_kind(ctx->ct, ctx->t, /*copy_str=*/false));
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
        /* Chan SHARES; Socket/File BORROW on NO_FURTHER_SPAWN — both the
         * cell's own answer, no mechanism. */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_STRUCT: {
        /* An `@extern` handle: SHARE, no proof (the raw pointer is identical
         * on both backends; there is no field to write) -- mirrors E1's own
         * extern-handle short-circuit inside byref_copy_kind, but reached
         * one level up here since the req obligation must NOT apply to a
         * handle. A MECHANISM override of the cell. */
        const velo_ast_node_t *sdecl =
            ctx->t != NULL ? nominal_decl(ctx->t) : NULL;
        if (sdecl != NULL && sdecl->flag) {
            return cross_ok(ARG_COPY_NONE);
        }
        if (sdecl == NULL) {
            return cross_decline_req("sync-call-to-async: this struct "
                                     "argument does not cross the spawn "
                                     "boundary",
                                     sem.req);
        }
        if (struct_type_boundary_copyable(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_STRUCT);
        }
        /* a struct whose shape is NOT boundary-copyable (it
         * holds a Socket/File, which no copy can duplicate; an @extern handle
         * field copies by pointer)
         * BORROWS instead — the caller's own pointer, on the same read-only
         * proof. Sound for the identical reason the handle itself borrows
         * at this edge (the Socket/File cell above): the caller is blocked
         * on the child for the whole call, and a read-only body leaves the
         * object exactly as the VM's shared one. Read through
         * struct_param_cross_mode (codegen.c), which also owns the RW tier
         * (E3's cell) and the aliasing rule. A struct that does not lower at
         * all is still refused, by the callee's own task_is_native fence. */
        cg_crossing_t cr = cross_admit(sem, ARG_COPY_NONE);
        cr.mode = CG_CROSS_MODE_BORROW;
        cr.aliasing_preserved = true;
        return cr;
    }
    case CG_CROSS_SUM_PROTOCOL:
        if (ctx->t != NULL &&
            cgproto_elem_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CGPROTO);
        }
        return cross_decline_req(
            "sync-call-to-async: this sum/protocol argument does not cross "
            "the spawn boundary (an obj struct behind it is not "
            "boundary-copyable)",
            sem.req);
    case CG_CROSS_CONTAINER:
        /* This cell decides ADMISSION (does a List/Set/Dict argument cross
         * at all, and what the copy mechanism WOULD be) for the GATE
         * (async_call_inputs_alias_free). The EMITTER (codegen_async_spawn.c's
         * ordinary-argument loop) does NOT read it: it still asks E1's own
         * CONTAINER cell through param_arg_copy_kind, the same mechanism
         * resolver every spawn argument uses regardless of which edge
         * admitted it — the same split CG_CROSS_STRUCT already has at this
         * edge. The two answers AGREE today (both reach
         * cg_container_copy_kind) -- one admission, so widening it
         * widens both. */
        {
            arg_copy_kind_t kind = ARG_COPY_NONE;
            if (cg_container_copy_kind(cg, ctx, CG_COPY_CROSSING,
                                       /*copy_str=*/false, /*handles_ok=*/true,
                                       &kind)) {
                return cross_admit(sem, kind);
            }
        }
        return cross_decline_req("sync-call-to-async: a mutable by-ref "
                                 "argument (the VM shares the reference; a "
                                 "spawn deep-copies)",
                                 sem.req);
    case CG_CROSS_ARRAY:
        /* The aligned copy E1's own cell names, on the same READ_ONLY proof
         * a container stands on. */
        return cross_admit(
            sem, byref_copy_kind(ctx->ct, ctx->t, /*copy_str=*/false));
    case CG_CROSS_FUNC:
        /* The cell SHARES (an immutable snapshot, §3.4 of the
         * function-values design). The hidden child realizes it by the region
         * copy E1 makes (emit_native_spawn_arg reads E1's cell, as a
         * container's and a struct's argument do), which is the share
         * exactly when no lambda of the signature captures something a copy
         * would detach from the caller's (fn_sig_copy_is_share). */
        if (fn_sig_copy_is_share(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline("sync-call-to-async: a lambda of this "
                             "function value's signature captures "
                             "anything but a scalar, enum, str or such a "
                             "function value (the VM shares it across the "
                             "call; a copy would not)");
    case CG_CROSS_TUPLE:
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_ERRUNION:
    case CG_CROSS_OTHER:
        /* A tuple / Dict-of-sum-protocol -- a NATIVE capability limit: the
         * read-only proof does not generalise to a value with no fields for
         * node_uses_binding_beyond_reads' walker to name the way it names a
         * struct FIELD (async_call_inputs_alias_free's own doc). Declined
         * with no proof named: no proof would admit it. */
        return cross_decline("sync-call-to-async: a mutable by-ref argument "
                             "(the VM shares the reference; a spawn "
                             "deep-copies)");
    }
    return cross_decline(NULL);
}

/* E3: a sync-call-to-async METHOD RECEIVER -- struct_param_cross_mode
 * (codegen.c), read by both the admission (async_call_inputs_alias_free)
 * and the emitter (lower_native_async_spawn_call, codegen_async_spawn.c).
 * Always CG_CROSS_STRUCT: the receiver-EXPRESSION half (is it a struct at all,
 * and does ITS shape cross) is a different, uncombined question
 * (call_to_async_ok_ex's own struct_crosses_boundary_ok check) -- this cell
 * answers only the body-use question, so it does not re-derive the shape
 * check E1/E2 already own.
 *
 * ONE FIXED CELL: a receiver always BORROWS when it crosses
 * through this edge at all, proof VELO_LANG_CROSS_REQ_RW_DIRECT. The PREFERRED
 * COPY tier (a provably read-only receiver, unchanged)
 * is NOT a second cell for the same class -- it is the identical COPY a
 * struct crosses a spawn boundary with everywhere else, so the caller
 * (struct_param_cross_mode) checks VELO_LANG_CROSS_REQ_READ_ONLY FIRST, before
 * ever consulting this edge, and only reaches this cell's BORROW/RW_DIRECT
 * answer on that proof's failure -- preserving the exact two-tier order
 * ("kept as the FIRST check and unconditionally preferred").
 *
 * The cell is the RW tier of EVERY struct parameter, not
 * only the receiver — struct_param_cross_mode reaches it for an ordinary
 * `mut` struct argument too (the RW_DIRECT walker is keyed on the
 * parameter's own spelling, so nothing in it was receiver-specific). The
 * edge keeps its name: the receiver is where the tier was born. */
static cg_crossing_t
cross_method_receiver(const cg_t *cg, cg_cross_class_t cls,
                      const cg_cross_ctx_t *ctx, velo_lang_crossing_t sem)
{
    (void)cg;
    (void)ctx;
    switch (cls) {
    case CG_CROSS_STRUCT:
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
    case CG_CROSS_SUM_PROTOCOL:
    case CG_CROSS_TUPLE:
    case CG_CROSS_CONTAINER:
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_ARRAY:
    case CG_CROSS_ERRUNION:
    case CG_CROSS_FUNC:
    case CG_CROSS_OTHER:
        /* REFUSE cells (a receiver is always a struct), declined by
         * cg_crossing_edge before this switch; kept for -Werror=switch. */
        return cross_decline(NULL);
    }
    return cross_decline(NULL);
}

/* E4: a sync-call-to-async RESULT -- the result arm of
 * async_callee_fences_ok (codegen_classify_call.c) + lower_child_future_fulfill
 * (codegen_async_fulfill.c). A `-> None` callee (CT_VOID) is NOT a cell here:
 * its admission depends on @p allow_void, a call-site parameter the table has
 * no way to carry, so the caller keeps that one check inline and never
 * classifies a CT_VOID result through this edge at all -- every OTHER
 * ctype's admission is unconditional, so folding void in would need a
 * per-call-site override no other cell has. No `req` column: the alias-
 * freedom proof that makes a by-reference result safe to copy out is
 * already established once, at E2/E3, before this edge is ever reached
 * (async_callee_fences_ok's own doc: "READ BY exactly one site... and READ
 * BEFORE ITS RESULT FENCE on purpose"). */
static cg_crossing_t
cross_sync_async_result(const cg_t *cg, cg_cross_class_t cls,
                        const cg_cross_ctx_t *ctx, velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
    case CG_CROSS_FILE:   /* MOVES as a Socket does (E5's SOCKET arm) */
    case CG_CROSS_SOCKET: /* the cell MOVES a Socket: see E5's
                           * SOCKET arm for the fulfill/adopt pair */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_STRUCT:
        /* A struct holding a Socket or File copies too, and each handle its
         * child owns moves (struct_type_moves_handles). */
        if (ctx->t != NULL && (struct_type_crosses_boundary_ok(cg, ctx->t) ||
                               struct_type_moves_handles(cg, ctx->t))) {
            return cross_admit(sem, ARG_COPY_STRUCT);
        }
        return cross_decline(
            "sync-call-to-async: this struct result does not cross the "
            "await boundary (a field of it cannot be deep-copied)");
    case CG_CROSS_ERRUNION: {
        /* A `Socket` ok half MOVES — see E5's SOCKET arm — and so do the
         * handles of a struct ok half (the STRUCT arm above). */
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL &&
            (eu_ok_ctype(ctx->t) == CT_SOCKET ||
             eu_ok_ctype(ctx->t) == CT_FILE) &&
            cg_result_keeps_sessions(cg, ctx->t)) {
            return cross_decline("sync-call-to-async: a Socket or File ok half "
                                 "with an @extern handle in its error half");
        }
        if (ctx->t != NULL &&
            eu_cname_buf_sync_moved(cg, ctx->t, buf, sizeof buf)) {
            return cross_admit(sem, ARG_COPY_NONE);
        }
        return cross_decline("sync-call-to-async: this fallible result's ok "
                             "half does not cross the await");
    }
    case CG_CROSS_FUNC:
        /* the cell SHARES (the caller is suspended on the
         * call); native realizes it as the same region copy an awaited
         * closure takes (lower_child_future_fulfill's closure arm, read
         * through the same await park), admitted on the same predicate. */
        if (fn_sig_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CLOSURE);
        }
        return cross_decline(CG_CROSS_FUNC_CAPTURES);
    /* A container, tuple or sum/protocol result COPIES exactly as an
     * awaited one does (E5's arms, the same predicates): the hidden child's
     * fulfill keys on the E5 cell, so its region copy and the caller's
     * await read are already E5's. */
    case CG_CROSS_CONTAINER: {
        arg_copy_kind_t kind = ARG_COPY_NONE;
        /* handles_ok: the callee minted any handle it returns in the
         * caller's pool (task_borrows_caller_chans). */
        if (cg_container_copy_kind(cg, ctx, CG_COPY_CROSSING,
                                   /*copy_str=*/false, /*handles_ok=*/true,
                                   &kind)) {
            return cross_admit(sem, kind);
        }
        return cross_decline("sync-call-to-async: this container result does "
                             "not cross the await (an element of it cannot "
                             "be deep-copied)");
    }
    case CG_CROSS_TUPLE: {
        char tb[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL && tup_cname_buf(cg, ctx->t, tb, sizeof tb) &&
            tuple_crosses_boundary_to_callee_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_TUPLE);
        }
        return cross_decline("sync-call-to-async: this tuple result does not "
                             "cross the await (a position has no native name, "
                             "cannot be copied, or could alias another)");
    }
    case CG_CROSS_SUM_PROTOCOL:
        if (ctx->t != NULL &&
            cgproto_elem_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CGPROTO);
        }
        return cross_decline("sync-call-to-async: this sum/protocol result "
                             "does not cross the await (a struct behind it is "
                             "not boundary-copyable)");
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
        /* The pointer: the callee minted it in the caller's pool, or was
         * handed it. Sound only because every type this edge admits holding
         * a handle (ct_is_handle) makes cg_type_may_hold_pool_handle, and so
         * task_borrows_caller_chans, true for its callee: this cell cannot
         * see the callee. */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_ARRAY:
    case CG_CROSS_OTHER:
        /* A future / range / None: REFUSE cells (E4 is
         * native-only). A struct-keyed dict of sums and an Array COPY in the
         * cell but have no native form at this edge. */
        return cross_decline(
            "sync-call-to-async: the result type does not cross the await");
    }
    return cross_decline(NULL);
}

/* E5: `name = await <future>` -- domain_await_ok's per-shape arms +
 * emit_native_async_run's result-arm classification (the two read the same
 * cells so a child's fulfill can never admit a shape the gate declined). */
static cg_crossing_t
cross_await_result(const cg_t *cg, cg_cross_class_t cls,
                   const cg_cross_ctx_t *ctx, velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
        /* By VALUE: a size-generic memcpy (velo_promise_fulfill /
         * velo_future_get), no per-type emitter work. */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_STRING:
        /* By REFERENCE (the bytes live in the child arena) -- unlike a
         * spawn argument, the child outlives nothing, so this is always a
         * deep copy (velo_cgstr_dup), never a share. */
        return cross_admit(sem, ARG_COPY_STR);
    case CG_CROSS_ERRUNION: {
        /* The union crosses by reference; admit iff the ok half is one the
         * crossing emitters render (eu_cname_buf's int/float/bool/str/
         * struct set). No arg_copy_kind_t mechanism -- the fulfill emitter
         * (lower_child_future_fulfill) has its own union-specific path. */
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL && eu_cname_buf_moved(cg, ctx->t, buf, sizeof buf)) {
            return cross_admit(sem, ARG_COPY_NONE);
        }
        return cross_decline("this fallible `await` result's ok half does "
                             "not cross the task boundary");
    }
    case CG_CROSS_TUPLE: {
        /* Two decline reasons for two different failure shapes: a shape with no
         * native name at all, vs. a shape that names but has more than one
         * aliasable position. */
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t == NULL || !tup_cname_buf(cg, ctx->t, buf, sizeof buf)) {
            return cross_decline("this tuple `await` result does not cross "
                                 "the task boundary");
        }
        if (!tuple_crosses_boundary_ok(cg, ctx->t)) {
            return cross_decline(
                "this tuple `await` result has more than one position that "
                "could alias another, or a container position that is not "
                "boundary-copyable, and does not cross the task boundary");
        }
        return cross_admit(sem, ARG_COPY_TUPLE);
    }
    case CG_CROSS_DICT_CGPROTO:
        return cross_decline("a dict of a sum/protocol type does not cross "
                             "an `await` result boundary yet");
    case CG_CROSS_STRUCT:
        if (ctx->t != NULL && struct_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline(CG_CROSS_AWAIT_FUNNEL);
    case CG_CROSS_SUM_PROTOCOL:
        if (ctx->t != NULL &&
            cgproto_elem_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CGPROTO);
        }
        return cross_decline(CG_CROSS_AWAIT_FUNNEL);
    case CG_CROSS_CONTAINER: {
        arg_copy_kind_t kind = ARG_COPY_NONE;
        if (cg_container_copy_kind(cg, ctx, CG_COPY_CROSSING,
                                   /*copy_str=*/false, /*handles_ok=*/false,
                                   &kind)) {
            return cross_admit(sem, kind);
        }
        return cross_decline(CG_CROSS_AWAIT_FUNNEL);
    }
    case CG_CROSS_ARRAY:
        return cross_admit(sem, ARG_COPY_ARRAY);
    case CG_CROSS_FILE:
    case CG_CROSS_SOCKET:
        /* A `Socket` (or `File`) RESULT leaving a finishing task — the E4 and
         * E5 SOCKET cells, and (through eu_cname_buf_moved) a `Socket ! E`
         * union's ok half on the same two edges. The shared cell MOVES it
         * (crossing.c), the result-side twin of E1's arg move: the child's
         * fulfill transfers the handle's pool slot into a holder the future
         * owns (velo_lang_socket_fulfill_moved) and the owner's await read
         * adopts it into its own pool (velo_lang_socket_adopt_moved), so
         * exactly one pool ever closes it — an unread result closes at the
         * future's last release. No checker proof is needed: the child is
         * finished, so nothing on its side can touch the handle again. A
         * File result moves the same way (velo_lang_file_fulfill_moved /
         * _adopt_moved), and so does a select capture (E6), whose read
         * adopts like an await. */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_FUNC:
        /* a closure minted in the child is copied into the
         * child's region by its own copy helper (lower_child_future_fulfill)
         * before the child's arena dies, and the owner adopts the region on
         * the await (boundary_value_is_byref names CT_FUNC by-ref). */
        if (fn_sig_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CLOSURE);
        }
        return cross_decline(CG_CROSS_FUNC_CAPTURES);
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_OTHER:
        /* Chan / a future: REFUSE cells, declined by cg_crossing_edge
         * before this switch. The rest of OTHER -- a range / None result,
         * which SHARES in the cell (what the VM does), or a type
         * with no native ctype, which has its kind's cell -- has no native
         * result form: a CAPABILITY decline, never a belt. */
        return cross_decline(CG_CROSS_AWAIT_FUNNEL);
    }
    return cross_decline(NULL);
}

/* E6: `case name = await <future>:` -- native_select_ok's capture arm.
 * Deliberately narrower than E5 (the design doc's census: no container) --
 * each asymmetry cell below declines with the same funnel reason a container
 * capture has always gotten, rather than reaching for E5's admission. A
 * STRUCT is admitted (an @extern handle, or a struct holding
 * one, is the motivating shape): the select emitter's by-reference capture
 * read (emit_await_region_read with the `void *` payload) is the await's,
 * and the child's fulfill is the same lower_child_future_fulfill arm, so the
 * cell is E5's struct rule verbatim. */
static cg_crossing_t
cross_select_capture(const cg_t *cg, cg_cross_class_t cls,
                     const cg_cross_ctx_t *ctx, velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_STRING:
        return cross_admit(sem, ARG_COPY_STR);
    case CG_CROSS_ARRAY:
        return cross_admit(sem, ARG_COPY_ARRAY);
    case CG_CROSS_SUM_PROTOCOL:
        if (ctx->t != NULL &&
            cgproto_elem_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CGPROTO);
        }
        return cross_decline(CG_CROSS_SELECT_FUNNEL);
    case CG_CROSS_ERRUNION: {
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL && eu_cname_buf(cg, ctx->t, buf, sizeof buf)) {
            return cross_admit(sem, ARG_COPY_NONE);
        }
        return cross_decline(CG_CROSS_SELECT_FUNNEL);
    }
    case CG_CROSS_TUPLE: {
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL && tup_cname_buf(cg, ctx->t, buf, sizeof buf) &&
            tuple_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_TUPLE);
        }
        return cross_decline(CG_CROSS_SELECT_FUNNEL);
    }
    case CG_CROSS_STRUCT:
        /* E5's struct rule (see this function's doc). */
        if (ctx->t != NULL && struct_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, false));
        }
        return cross_decline(CG_CROSS_SELECT_FUNNEL);
    /* Asymmetry cells (container / dict-of-sum / a function value: the
     * shared cell COPIES them as E5 does; the native capture has no form
     * for them), named explicitly so a future widening is a one-cell
     * change, not a rediscovery — and the REFUSE cells (Chan / a
     * future), declined by cg_crossing_edge before this switch; the rest
     * of OTHER (range / None SHARE, a type with no native
     * ctype) is a capability decline here. */
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
        /* MOVES as at E5: the winning capture adopts the handle out of the
         * cell's holder (the select read's handle arm). */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_CONTAINER:
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_FUNC: /* the cell COPIES as E5's does; the
                         * native capture has no closure form */
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_OTHER:
        return cross_decline(CG_CROSS_SELECT_FUNNEL);
    }
    return cross_decline(NULL);
}

/* E7: a channel `send`/`recv` BY-REFERENCE element --
 * chan_elem_crosses_boundary_ok + byref_copy_kind(copy_str=true). Reached
 * only for an element already known to be by-reference (boundary_value_is_
 * byref at the call site), so the "everything else" arm below mirrors
 * chan_elem_crosses_boundary_ok's own `default:` -- container_crosses_
 * boundary_ok, which structurally answers false for a shape that is not an
 * admitted List/Set/Dict (a scalar, Array/Tensor, or a Dict whose value is a
 * sum/protocol: the same shape E1/E5 name with their own DICT_CGPROTO cell,
 * reached here through the generic container predicate instead and so
 * declining with no named reason --
 * chan_elem_crosses_boundary_ok never calls CG_DECLINE itself). An
 * `@extern` handle element is admitted (it SHARES by value,
 * ARG_COPY_NONE -- push_region_copy_expr stores the raw pointer in the
 * envelope); the asymmetry with E1/E5 that remains is that a struct element
 * asks struct_decl_boundary_copyable (which admits a handle FIELD and
 * LIST/DICT-of-handle), not struct_decl_crosses_boundary_ok. */
static cg_crossing_t
cross_chan_elem(const cg_t *cg, cg_cross_class_t cls, const cg_cross_ctx_t *ctx,
                velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_STRING:
        return cross_admit(sem,
                           byref_copy_kind(ctx->ct, ctx->t, /*copy_str=*/true));
    case CG_CROSS_TUPLE: {
        char buf[CG_CNAME_BUF_MAX];
        if (ctx->t != NULL && tup_cname_buf(cg, ctx->t, buf, sizeof buf) &&
            tuple_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, true));
        }
        return cross_decline(NULL);
    }
    case CG_CROSS_STRUCT:
        if (ctx->t != NULL && (struct_is_extern_handle(nominal_decl(ctx->t)) ||
                               struct_type_boundary_copyable(cg, ctx->t))) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, true));
        }
        return cross_decline(NULL);
    case CG_CROSS_SUM_PROTOCOL:
        if (ctx->t != NULL &&
            cgproto_elem_type_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, byref_copy_kind(ctx->ct, ctx->t, true));
        }
        return cross_decline(NULL);
    case CG_CROSS_SCALAR:
        if (ctx->ct == CT_OPTIONAL) {
            /* a `T | None` record: copied by value into the envelope's
             * region slot (push_chan_env_build_open), nothing to mint */
            return cross_admit(sem, ARG_COPY_NONE);
        }
        /* FALLTHROUGH */
    case CG_CROSS_CONTAINER:
    case CG_CROSS_DICT_CGPROTO:
        /* A scalar SHARES the slot by value and never takes this by-ref
         * path (the container predicate answers false for it, as before). */
        {
            arg_copy_kind_t kind = ARG_COPY_NONE;
            if (cg_container_copy_kind(cg, ctx, CG_COPY_CROSSING,
                                       /*copy_str=*/true, /*handles_ok=*/false,
                                       &kind)) {
                return cross_admit(sem, kind);
            }
        }
        return cross_decline(NULL);
    case CG_CROSS_ENUM:
        /* an enum rides the slot by value, like an int */
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_FUNC:
        /* the cell COPIES (a pure function value): the record is re-minted
         * in the crossing region, as an awaited closure's is, admitted on
         * the same predicate. */
        if (fn_sig_crosses_boundary_ok(cg, ctx->t)) {
            return cross_admit(sem, ARG_COPY_CLOSURE);
        }
        return cross_decline(CG_CROSS_FUNC_CAPTURES);
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
    case CG_CROSS_ARRAY:
    case CG_CROSS_ERRUNION:
    case CG_CROSS_OTHER:
        /* REFUSE cells (the checker's chan_elem_boundary_ok refuses the
         * same ones), declined by cg_crossing_edge before this switch --
         * except a CG_CROSS_OTHER whose static type is a container with no
         * native ctype (its row COPIES): a capability decline, as before. */
        return cross_decline(NULL);
    }
    return cross_decline(NULL);
}

/* E8: a `parallel for` child's by-pointer argument --
 * param_arg_copy_kind's `pfor_spawn` marker arm, for an Array/Tensor or a
 * List of scalars (velo_lang_cross_pfor_shares). Always BORROWED: children
 * write disjoint slots of the buffer, only read a List, and the Domain drain
 * is the join barrier (docs/parallel-for.md §10.3), so unlike an ordinary
 * spawn argument (E1, a region copy) this crosses BY POINTER, uncopied. */
static cg_crossing_t
cross_pfor_buffer(const cg_t *cg, cg_cross_class_t cls,
                  const cg_cross_ctx_t *ctx, velo_lang_crossing_t sem)
{
    (void)cg;
    (void)ctx;
    switch (cls) {
    case CG_CROSS_ARRAY:
    case CG_CROSS_CONTAINER:
        return cross_admit(sem, ARG_COPY_NONE);
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
    case CG_CROSS_STRUCT:
    case CG_CROSS_SUM_PROTOCOL:
    case CG_CROSS_TUPLE:
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_ERRUNION:
    case CG_CROSS_FUNC:
    case CG_CROSS_OTHER:
        /* REFUSE cells (param_arg_copy_kind asks this edge only for a
         * parameter marked pfor_spawn that velo_lang_cross_pfor_shares). */
        return cross_decline(NULL);
    }
    return cross_decline(NULL);
}

/* `x.deepcopy()`: no task boundary, but the SAME
 * copy a spawn argument makes -- the edge's member cells are E1's, and the
 * native mechanism (byref_copy_kind's helper, its boundary-copyable shape
 * tests) is E1's too, read here rather than restated: every compound class
 * the receiver can have is answered by cross_spawn_arg, whose COPY the
 * `.deepcopy()` emitter performs into the task's own arena instead of a
 * spawn region -- except a CONTAINER, which reads the one container
 * admission (cg_container_copy_kind) in DEEP mode, the minted generator's mode
 * that may share an immutable slot. A decline keeps this edge's
 * own funnel text. A File / Socket
 * never reaches here (its REFUSE cell declines first, and the checker refuses
 * it); a by-value or immutable class has no `.deepcopy()` (the checker's
 * table), so it declines rather than inventing a mechanism. */
static cg_crossing_t
cross_deepcopy(const cg_t *cg, cg_cross_class_t cls, const cg_cross_ctx_t *ctx,
               velo_lang_crossing_t sem)
{
    switch (cls) {
    case CG_CROSS_STRUCT:
    case CG_CROSS_SUM_PROTOCOL:
    case CG_CROSS_TUPLE:
    case CG_CROSS_CONTAINER:
    case CG_CROSS_DICT_CGPROTO:
    case CG_CROSS_ARRAY: {
        arg_copy_kind_t kind = ARG_COPY_NONE;
        if (cls == CG_CROSS_CONTAINER &&
            cg_container_copy_kind(cg, ctx, CG_COPY_DEEP, /*copy_str=*/false,
                                   /*handles_ok=*/true, &kind)) {
            /* the ONE container admission, DEEP -- the
             * flat E1 dup where it copies, else the minted generator, whose
             * DEEP helper may leave an immutable str / tuple slot shared in
             * the arena it was handed (right for `.deepcopy()`'s own arena;
             * a crossing re-mints them, CROSSING mode). */
            return cross_admit(sem, kind);
        }
        if (cls == CG_CROSS_CONTAINER) {
            return cross_decline(CG_CROSS_DEEPCOPY_FUNNEL);
        }
        cg_crossing_t cr = cross_spawn_arg(cg, cls, ctx, sem);
        if (cr.mode == CG_CROSS_MODE_DECLINE) {
            cr.reason = CG_CROSS_DEEPCOPY_FUNNEL;
        }
        return cr;
    }
    case CG_CROSS_SCALAR:
    case CG_CROSS_ENUM:
    case CG_CROSS_STRING:
    case CG_CROSS_CHAN:
    case CG_CROSS_SHARED:
    case CG_CROSS_SOCKET:
    case CG_CROSS_FILE:
    case CG_CROSS_ERRUNION:
    case CG_CROSS_FUNC:
    case CG_CROSS_OTHER:
        return cross_decline(CG_CROSS_DEEPCOPY_FUNNEL);
    }
    return cross_decline(CG_CROSS_DEEPCOPY_FUNNEL);
}

static cg_crossing_t cg_crossing_edge(const cg_t *cg,
                                      velo_lang_cross_edge_t edge,
                                      cg_cross_class_t cls,
                                      const cg_cross_ctx_t *ctx);

/* @ref cg_crossing (codegen_copy_internal.h). */
cg_crossing_t
cg_crossing(const cg_t *cg, velo_lang_cross_edge_t edge, cg_cross_class_t cls,
            const cg_cross_ctx_t *ctx)
{
    /* a struct with a `Chan` field crosses INTO a child (the
     * pointer is shared, the minting scope outlives its children) but never
     * OUT of one — a result, a select capture or a pfor buffer could carry a
     * channel past its owning pool's free. A channel ELEMENT shares it
     * COUNTED: the envelope holds a reference (velo_chan_copy_share). */
    bool counted = edge == VELO_LANG_CROSS_CHAN_ELEM;
    bool out_of_child = edge == VELO_LANG_CROSS_SYNC_ASYNC_RESULT ||
                        edge == VELO_LANG_CROSS_AWAIT_RESULT ||
                        edge == VELO_LANG_CROSS_SELECT_CAPTURE ||
                        edge == VELO_LANG_CROSS_PFOR_BUFFER;
    bool prev_counted = cg_chan_field_counted_set(counted);
    bool prev_share = counted        ? cg_chan_field_share_set(true)
                      : out_of_child ? cg_chan_field_share_set(false)
                                     : false;
    /* The spawn argument's and the channel element's emitters check the
     * run-time refusal after their copy (emit_native_spawn_arg,
     * push_chan_env_build_open), so a protocol value whose satisfier may hold
     * a File / Socket crosses them (DEC-ND-6); an element also refuses a Chan
     * or shared collection there, which a spawn argument shares. An awaited
     * or select-captured protocol result is refused the same way, where it
     * is read (lower_child_future_fulfill, emit_await_region_read_ex), and
     * `.deepcopy()`'s own copy at its statement (lower_call_deepcopy), which
     * shares a conduit as a spawn argument does. */
    bool elem = edge == VELO_LANG_CROSS_CHAN_ELEM;
    bool await_proto = (edge == VELO_LANG_CROSS_AWAIT_RESULT ||
                        edge == VELO_LANG_CROSS_SELECT_CAPTURE) &&
                       protocol_decl_of_type(ctx->t) != NULL;
    bool refuse = ((edge == VELO_LANG_CROSS_SPAWN_ARG || elem ||
                    edge == VELO_LANG_CROSS_DEEPCOPY) &&
                   (cls == CG_CROSS_SUM_PROTOCOL || cls == CG_CROSS_STRUCT)) ||
                  await_proto;
    bool prev_refuse = cg_refuse_edge_set(refuse);
    bool prev_conduits =
        cg_refuse_conduits_set((elem || await_proto) && refuse);
    cg_crossing_t r = cg_crossing_edge(cg, edge, cls, ctx);
    (void)cg_refuse_conduits_set(prev_conduits);
    (void)cg_refuse_edge_set(prev_refuse);
    if (counted || out_of_child) {
        (void)cg_chan_field_share_set(prev_share);
    }
    (void)cg_chan_field_counted_set(prev_counted);
    return r;
}

/* The decline text an edge gives a REFUSE cell — the text that edge's own
 * funnel gave the same classes before the cells moved to crossing.c (the
 * census and the why-not-native rows match on it). E1 and E2 have no
 * REFUSE cell today; their funnels are named all the same. */
static const char *
cross_refuse_reason(velo_lang_cross_edge_t edge)
{
    switch (edge) {
    case VELO_LANG_CROSS_SPAWN_ARG:
        return CG_CROSS_SPAWN_FUNNEL;
    case VELO_LANG_CROSS_SYNC_ASYNC_ARG:
        return "sync-call-to-async: a mutable by-ref argument (the VM shares "
               "the reference; a spawn deep-copies)";
    case VELO_LANG_CROSS_SYNC_ASYNC_RESULT:
        return "sync-call-to-async: the result type does not cross the await";
    case VELO_LANG_CROSS_AWAIT_RESULT:
        return CG_CROSS_AWAIT_FUNNEL;
    case VELO_LANG_CROSS_SELECT_CAPTURE:
        return CG_CROSS_SELECT_FUNNEL;
    case VELO_LANG_CROSS_DEEPCOPY:
        return CG_CROSS_DEEPCOPY_FUNNEL;
    case VELO_LANG_CROSS_METHOD_RECEIVER:
    case VELO_LANG_CROSS_CHAN_ELEM:
    case VELO_LANG_CROSS_PFOR_BUFFER:
        return NULL;
    }
    return NULL;
}

/* The per-edge dispatch behind cg_crossing: the SHARED cell first
 * (crossing.c — a REFUSE cell declines here, before any native shape
 * test), then the edge's native half. */
static cg_crossing_t
cg_crossing_edge(const cg_t *cg, velo_lang_cross_edge_t edge,
                 cg_cross_class_t cls, const cg_cross_ctx_t *ctx)
{
    velo_lang_crossing_t sem =
        velo_lang_crossing(edge, cg_cross_row(cls, ctx->t));
    if (sem.mode == VELO_LANG_CROSS_MODE_REFUSE) {
        cg_crossing_t cr = cross_decline(cross_refuse_reason(edge));
        cr.refused = true;
        return cr;
    }
    switch (edge) {
    case VELO_LANG_CROSS_SPAWN_ARG:
        return cross_spawn_arg(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_SYNC_ASYNC_ARG:
        return cross_sync_async_arg(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_METHOD_RECEIVER:
        return cross_method_receiver(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_SYNC_ASYNC_RESULT:
        return cross_sync_async_result(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_AWAIT_RESULT:
        return cross_await_result(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_SELECT_CAPTURE:
        return cross_select_capture(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_CHAN_ELEM:
        return cross_chan_elem(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_PFOR_BUFFER:
        return cross_pfor_buffer(cg, cls, ctx, sem);
    case VELO_LANG_CROSS_DEEPCOPY:
        return cross_deepcopy(cg, cls, ctx, sem);
    }
    /* Unreachable: -Werror=switch proves every velo_lang_cross_edge_t value
     * has a case above (codegen_seq.c's cg_expr_operands carries the
     * identical trailer and the identical reason for it). */
    return cross_decline(NULL);
}
