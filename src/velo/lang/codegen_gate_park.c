/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C backend's PARK gates (split from codegen_gate.c; the
 * family's overview is codegen_gate.c's header, the cross-file seam
 * codegen_gate_internal.h): what may cross a channel, the recv / ask /
 * reply / by-ref send operands, the socket and tls park binds, the recv-first
 * loop rule, the loop-control analyses the goto-machine loops need, the
 * `coop while` / `coop for` / plain park-loop gates, and the async branch,
 * `if` and `match` gates (async_branch_ok, native_async_if_ok,
 * native_async_match_ok). */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/exit_plan.h" /* the gate reads the plan */
#include "velo/lang/native.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* velo_lang_type fields (the ask reply's ->key) */

/* The E7 cell for one channel PAYLOAD type @p pt — a channel's element, or a
 * request channel's REPLY type (a reply crosses back exactly
 * as a by-ref element crosses forward, region + envelope). */
static bool
chan_payload_crosses_boundary_ok(const cg_t *cg,
                                 const struct velo_lang_type *pt)
{
    /* the channel-element column of the crossing table
     * (codegen_cross.c's cross_chan_elem) — same per-shape rules (tuple/
     * struct/sum-protocol/default), no decline reason ever named here
     * before this table existed and still none, since this function never
     * called CG_DECLINE itself. */
    cg_ctype_t pct = ctype_of_type(pt);
    cg_cross_ctx_t ctx = {.ct = pct, .t = pt};
    cg_cross_class_t cls = cg_cross_classify(pct, pt);
    cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_CHAN_ELEM, cls, &ctx);
    /* A REFUSE cell is the checker's (chan_elem_boundary_ok): the
     * silent belt -- assert first, then decline as before (this predicate
     * names no reason; its callers do). */
    assert(!cr.refused &&
           "checker rule drifted: a channel payload's E7 REFUSE cell");
    return cr.mode != CG_CROSS_MODE_DECLINE;
}

/* True if a channel's BY-REFERENCE element may cross a task boundary natively:
 * the sender's deep copy has to clone it into a region with no pointer left
 * pointing outside. The same predicate set a spawn argument uses, keyed on
 * @p cht (the CHANNEL's type — a Dog sent on a Chan[Animal] crosses as the sum,
 * so the ELEMENT type decides, not the sent value's own type). Both ends of the
 * channel gate on this, so a program never lowers a send the receiver could not
 * take, or the reverse. */
static bool
chan_elem_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *cht)
{
    return chan_payload_crosses_boundary_ok(cg, container_elem_type_of(cht));
}

/* A request channel's VALUE operand (an ask's request, a reply's answer):
 * native as an expression, and a scalar or a payload the E7 cell copies
 * across. @p n is the ask/reply call. */
static bool
chan_req_value_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const struct velo_lang_type *pt = chan_op_payload_type(n);
    cg_ctype_t pct = ctype_of_type(pt);
    if (!native_expr_ok(cg, mod, n->items.items[1])) {
        return false;
    }
    if (chan_payload_rides_envelope(pct)) {
        return chan_payload_crosses_boundary_ok(cg, pt);
    }
    return chan_payload_is_word(pct);
}

/* Gate for `reply(ch, v)` in statement position. The
 * channel is evaluated ONCE into a local by lower_chan_reply, so any native
 * channel expression will do; it must be a REQUEST channel (the checker
 * already refused anything else — restated so the emitter's key read is
 * never NULL). */
bool
chan_reply_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n == NULL || !node_is_chan_reply(n) ||
        ctype_of(n->items.items[0]) != CT_CHAN ||
        !node_chan_is_request(n->items.items[0]) ||
        !native_expr_ok(cg, mod, n->items.items[0])) {
        return CG_DECLINE(n, "a reply whose channel is not a native request "
                             "channel expression");
    }
    if (!chan_req_value_ok(cg, mod, n)) {
        return CG_DECLINE(n, "a reply whose value does not cross the task "
                             "boundary natively");
    }
    return true;
}

/* Gate for a BY-REFERENCE `send(ch, v)` in statement position (the only
 * position it lowers — the region/envelope build needs statements). */
bool
chan_byref_send_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* A `send(ch, None)` on a sum/protocol channel needs no special case: the
     * None lowers through lower_native_expr_to into the None cgproto
     * ({VELO_CGPROTO_NONE_TAG, NULL}), which velo_cgproto_copy carries across
     * unchanged (obj == NULL copies to itself). It briefly DECLINED here, back
     * when a None in a sum/protocol slot still emitted a bare NULL and this was
     * the only such site that could be fixed without giving
     * None a cgproto representation. */
    /* Under the chan-cap latch a send is a PARK point whose channel expression
     * is emitted four times (the closed check, the fullness check, the wake
     * future, and the send itself), so it must be re-readable
     * (chan_park_operand_ok: a NAME or a struct-field read) — the identical
     * restriction native_expr_ok's scalar-send arm carries, and for the
     * identical reason. It was absent here while it could not matter: a by-ref
     * send under the latch could only sit at a task's top level, which declines
     * for other reasons. Admitting a NESTED send made it reachable, and a
     * side-effecting channel expression (`send(pick(b), xs)`, a printing
     * pick) then ran three extra times — a backend DIVERGENCE, not a decline
     * (VM `pick / 6`, native `pick / pick / pick / 6`). */
    if (!(n->items.count == 2 && ctype_of(n->items.items[0]) == CT_CHAN &&
          (!cg->native_has_chan_cap ||
           chan_park_operand_ok(n->items.items[0])) &&
          native_expr_ok(cg, mod, n->items.items[0]) &&
          native_expr_ok(cg, mod, n->items.items[1]))) {
        return false;
    }
    /* Named: a File / Socket behind a protocol element is the
     * VM's run-time refusal; native has no copy for the implementor. */
    if (!chan_elem_crosses_boundary_ok(cg, n->items.items[0]->rtype)) {
        /* say WHICH member -- a File / Socket held by an
         * implementor of a protocol element is the VM's run-time refusal
         * (the checker cannot see it); native has no copy for it. */
        if (cg_type_holds_handle(
                cg, container_elem_type_of(n->items.items[0]->rtype),
                /*behind_protocol=*/true)) {
            return CG_DECLINE(n, "a channel element holds a File or Socket "
                                 "behind a protocol: the VM refuses it at "
                                 "run time, native has no copy for it");
        }
        if (cg_type_reaches_chan(
                cg, container_elem_type_of(n->items.items[0]->rtype))) {
            return CG_DECLINE(n, "a channel element holds a Chan the native "
                                 "copy cannot count (one behind a "
                                 "protocol: the VM refuses it at run "
                                 "time), or a member no copy can "
                                 "duplicate");
        }
        return CG_DECLINE(n, "a by-reference channel element does not cross "
                             "the task boundary natively (a member no copy "
                             "can duplicate)");
    }
    return true;
}

/* A `<name> [op]= recv(ch)` binding (a LET, or a plain/augmented ASSIGN to an
 * IDENT) whose whole right-hand side is a channel `recv` — the parking form. */
bool
stmt_is_recv_bind(const velo_ast_node_t *st)
{
    if (st->kind == VELO_AST_LET) {
        return st->b != NULL && node_is_chan_recv(st->b);
    }
    if (st->kind == VELO_AST_ASSIGN && st->a != NULL &&
        st->a->kind == VELO_AST_IDENT &&
        (st->op == VELO_TOK_ASSIGN || cg_park_augassign(st->op))) {
        return st->b != NULL && node_is_chan_recv(st->b);
    }
    return false;
}

/* A bare, DISCARDED `recv(ch)` statement — the EXPR_STMT twin of
 * stmt_is_recv_bind above, for a value nobody binds. It still
 * parks exactly like the bound form (recv_call_ok is the same shape rule:
 * one re-readable channel operand, an element that is scalar or crosses the
 * boundary), so every reader that treats stmt_is_recv_bind as a park position
 * needs this term beside it. What differs is only the EMISSION: a by-reference
 * element's adopted region is released at once here
 * (emit_async_recv_park_into's `discard` arm), rather than persisted into a
 * slot or the task's region pool for a name that will read it later. */
bool
stmt_is_recv_discard(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
           node_is_chan_recv(st->a);
}

/* A timed recv's or a socket or TLS call's `timeout=` KWARG: a native int
 * duration, an `int | None`, or the literal `None` (emit_timeout_operand
 * lowers each; velo/lang/io_timeout.h). */
static bool
timeout_kw_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *kw)
{
    if (kw->kind != VELO_AST_KWARG || kw->a == NULL) {
        return false;
    }
    if (kw->a->kind == VELO_AST_NONE) {
        return true;
    }
    const struct velo_lang_type *t = tsubst_resolve(kw->a->rtype);
    bool opt_int = ctype_of(kw->a) == CT_OPTIONAL && t != NULL &&
                   t->kind == VELO_LT_OPTIONAL &&
                   tsubst_resolve(t->elem) != NULL &&
                   tsubst_resolve(t->elem)->kind == VELO_LT_INT;
    return (ctype_of(kw->a) == CT_INT || opt_int) &&
           native_expr_ok(cg, mod, kw->a);
}

/* The shape rule for a `recv(ch)` CALL alone:
 * a Chan operand chan_park_operand_ok admits (a NAME or, a
 * struct-field read over one), because the channel expression is
 * emitted up to three times per park (the try_recv poll, the closed check
 * in a close-containing program, and the wake future it awaits) and must
 * therefore be side-effect-free, plus the element-type rules (scalar, or a
 * BY-REFERENCE element the sender can copy across the boundary). Factored
 * out of recv_bind_ok, which layers ONE more rule on top (a compound
 * `+=`/`-=` target may only ever bind a scalar) that only makes sense for
 * an actual LET/ASSIGN target — a `match` SUBJECT hoist (@ref
 * match_subject_park_hoist_ok) has no such target and always binds fresh,
 * so it shares this half and not that one. */
static bool
recv_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *recv)
{
    /* An `ask(ch, v)` shares this whole rule — the re-readable
     * channel operand (emitted several times per park), the delivered value's
     * element rules (the call's rtype is the REPLY type) — and layers its
     * POST half on top: a request channel, and a request value that is
     * native and crosses (chan_req_value_ok, the send's own admission). */
    bool ask = node_is_chan_ask(recv);
    bool timed = node_is_timed_recv(recv);
    if (recv == NULL || !node_is_chan_recv(recv) ||
        recv->items.count != (ask ? 2U : 1U) + (timed ? 1U : 0U) ||
        !chan_park_operand_ok(recv->items.items[0]) ||
        ctype_of(recv->items.items[0]) != CT_CHAN ||
        !native_expr_ok(cg, mod, recv->items.items[0])) {
        return false;
    }
    if (ask && (!node_chan_is_request(recv->items.items[0]) ||
                !chan_req_value_ok(cg, mod, recv))) {
        return CG_DECLINE(recv, "an ask whose request does not cross the "
                                "task boundary natively");
    }
    if (timed) {
        /* the timeout, evaluated once on the first pass */
        if (!timeout_kw_ok(cg, mod, timed_recv_timeout_kw(recv))) {
            return CG_DECLINE(recv, "a timed recv whose timeout does not "
                                    "lower natively");
        }
        if (ask && ctype_of(recv) != CT_ERRUNION) {
            return CG_DECLINE(recv, "a timed ask whose result is not "
                                    "`Resp ! TimeoutError`");
        }
        if (!ask && (node_chan_is_request(recv->items.items[0]) ||
                     ctype_of(recv) != CT_ERRUNION)) {
            return CG_DECLINE(recv, "a timed recv on a request channel");
        }
    }
    const struct velo_lang_type *cht =
        tsubst_resolve(recv->items.items[0]->rtype);
    cg_ctype_t pct = recv_payload_ctype(recv);
    if (chan_payload_rides_envelope(pct)) {
        /* The DELIVERED value's crossing: a recv's element, an ask's
         * reply. */
        return chan_payload_crosses_boundary_ok(
            cg, ask && cht != NULL ? tsubst_resolve(cht->key)
                                   : container_elem_type_of(cht));
    }
    return chan_payload_is_word(pct) || chan_payload_is_counted(pct);
}

/* @ref chan_for_ok (codegen_gate_internal.h). The shape rules are
 * recv_call_ok's, applied to the loop head's implicit `recv(ch)`: one
 * re-readable channel operand (a bare NAME here -- the VM holds the channel
 * once at loop entry, the native head re-reads it every pass, so a body that
 * rebinds the name would desync and is refused), a non-request channel (a
 * request channel's recv takes a CALL, never a `for` element), and an element
 * that is a scalar or crosses the boundary. A multi-target `for` is
 * another shape. Plain and coop alike (the coop yield is the emitter's).
 */
bool
chan_for_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (!node_is_chan_for(n) || n->items.count != 0 || n->c == NULL) {
        return false;
    }
    const velo_ast_node_t *ch = n->b;
    if (ch->kind == VELO_AST_ATTR) {
        /* A single recv / send park reads a field operand safely (nothing runs
         * between its reads), but the loop body runs between the head's
         * re-reads: a body that rebinds the field would desync from the VM,
         * which holds the channel once. The park hoist binds the field to a
         * temp ahead of the loop, so this arm is a belt for a tree the hoist
         * did not walk. */
        return CG_DECLINE(n, "a `for` over a channel FIELD: the loop head "
                             "re-reads the field every pass where the VM "
                             "holds the channel once (bind it to a local "
                             "first)");
    }
    if (ch->kind != VELO_AST_IDENT || ch->text == NULL ||
        !native_expr_ok(cg, mod, ch) ||
        /* a backstop: the checker already refuses a request channel here */
        node_chan_is_request(ch)) {
        return CG_DECLINE(n, "a `for` over a channel needs a plain channel "
                             "name that lowers (not a request channel)");
    }
    if (velo_ast_subtree_writes_name(n->c, ch->text, ch->text_len)) {
        return CG_DECLINE(n, "a `for` over a channel cannot rebind the channel "
                             "name in its body -- the loop head re-reads that "
                             "name each pass, the VM holds the channel once");
    }
    const struct velo_lang_type *elem = chan_for_elem_type(n);
    if (elem == NULL) {
        return CG_DECLINE(n, "a `for` over a channel has no resolved element "
                             "type");
    }
    return chan_elem_delivered_ok(cg, elem)
               ? true
               : CG_DECLINE(n, "a `for` over a channel whose element "
                               "type does not cross the channel natively");
}

/* @ref chan_elem_delivered_ok (codegen_gate_internal.h). */
bool
chan_elem_delivered_ok(const cg_t *cg, const struct velo_lang_type *elem)
{
    cg_ctype_t ct = ctype_of_type(elem);
    return chan_payload_rides_envelope(ct)
               ? chan_payload_crosses_boundary_ok(cg, elem)
               : (chan_payload_is_word(ct) || chan_payload_is_counted(ct));
}

/* True if @p bind is a recv-bind the park emitter can lower.
 *
 * The shape rules are the RECV PARK's, not the loop's, so this is shared by
 * `while_is_recv_loop` and by the standalone single-recv admission — one
 * spelling, since both feed the same emit_async_recv_park. */
bool
recv_bind_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *bind)
{
    if (bind == NULL || !stmt_is_recv_bind(bind) ||
        !recv_call_ok(cg, mod, bind->b)) {
        return false;
    }
    /* stmt_is_recv_bind already implies a non-NULL rhs; spelling it again is
     * for the static analyser, which cannot carry that across the call. */
    const velo_ast_node_t *recv = bind->b;
    /* A BY-REFERENCE element: the receiver adopts the sender's region, so the
     * bind is a plain `=` (`+=`/`-=` are arithmetic, hence scalar-only).
     * recv_call_ok already proved the element itself is either scalar or one
     * that crosses the boundary — the ONE rule this layers on top. */
    if (chan_payload_rides_envelope(ctype_of(recv)) &&
        bind->kind == VELO_AST_ASSIGN && bind->op != VELO_TOK_ASSIGN) {
        return false;
    }
    return true;
}

/* True if @p st is a discarded recv (`recv(ch)` as a bare statement) the park
 * emitter can lower — recv_bind_ok's EXPR_STMT twin, sharing the identical
 * recv_call_ok shape rule. There is no destination to restrict a compound op
 * against (recv_bind_ok's own extra rule above), because a discard binds
 * nothing at all: every element kind — scalar or one that crosses the boundary
 * — takes the same single emission path (emit_async_recv_park_into's `discard`
 * arm releases a by-reference element's adopted region at once, rather than
 * persisting it into a slot or the task's region pool for a name that will read
 * it later). */
bool
recv_discard_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    return stmt_is_recv_discard(st) && recv_call_ok(cg, mod, st->a);
}

/* The shape rule for a socket-park LET/ASSIGN rhs, shared by
 * both AST kinds (the LET arm and the ASSIGN arm in native_stmt_ok) exactly
 * as recv_bind_ok is shared by the standalone-recv and recv-loop admissions
 * above: accept(s)/sock_recv(c) take one Socket argument and their own
 * recorded rtype IS the target type -- no LET/ASSIGN annotation is
 * consulted here either, matching recv_bind_ok's identical choice (the
 * checker already guarantees an explicit annotation agrees with it).
 * sock_read(s, max) is the same shape plus a second native int argument,
 * its own rtype the error union `str ! IoError` (ct_is_native admits
 * CT_ERRUNION). sock_write (the arm below) is the write twin.
 *
 * sock_read's OPTIONAL third item (`timeout=<duration>`) is
 * admitted here too: the checker has already validated it is a `timeout`
 * KWARG (typecheck_call.c's own sock_read arm), so this only needs to check its
 * VALUE's shape -- a native int, side-effect-checked exactly like `max`. A
 * malformed 3rd item (the checker-less compile path, mirroring every other
 * shape predicate's defensiveness in this file) declines rather than reads
 * a KWARG's `->a` off a node that is not one. */
bool
socket_park_bind_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs)
{
    /* `sock_send`'s None has no C value: it lowers only as a bare statement
     * (native_stmt_ok's EXPR_STMT arm), never bound. */
    if (node_is_sock_send_call(rhs) || !ct_is_native(ctype_of(rhs))) {
        return false;
    }
    /* `connect`: an address, an optional port, an optional `timeout` KWARG. */
    if (node_is_connect_call(rhs)) {
        const velo_ast_node_t *port = connect_port_arg(rhs);
        const velo_ast_node_t *kw = connect_timeout_kwarg(rhs);
        if (rhs->items.count != 1u + (port != NULL) + (kw != NULL) ||
            ctype_of(rhs->items.items[0]) != CT_STRING ||
            !native_expr_ok(cg, mod, rhs->items.items[0])) {
            return false;
        }
        if (port != NULL &&
            (ctype_of(port) != CT_INT || !native_expr_ok(cg, mod, port))) {
            return false;
        }
        return kw == NULL || timeout_kw_ok(cg, mod, kw);
    }
    if (node_is_sock_read_call(rhs)) {
        if (rhs->items.count != 2 && rhs->items.count != 3) {
            return false;
        }
        if (ctype_of(rhs->items.items[0]) != CT_SOCKET ||
            !native_expr_ok(cg, mod, rhs->items.items[0]) ||
            ctype_of(rhs->items.items[1]) != CT_INT ||
            !native_expr_ok(cg, mod, rhs->items.items[1])) {
            return false;
        }
        return rhs->items.count == 2 ||
               timeout_kw_ok(cg, mod, rhs->items.items[2]);
    }
    /* `sock_write(s, data[, timeout=<duration>])`: a Socket, a str, and the
     * same optional `timeout` KWARG-with-a-native-int shape sock_read's own
     * 3rd-item check has just above. The emitter captures
     * `sock`/`data`/`timeout` from source EXACTLY ONCE, persisted into the
     * task struct (emit_async_socket_write_park_into's own doc comment), so
     * an expensive or side-effecting data operand (`sock_write(s, render())`)
     * is not re-run on every not-yet-writable/partial-write re-entry and
     * needs no restriction here. */
    if (node_is_sock_write_call(rhs)) {
        if ((rhs->items.count != 2 && rhs->items.count != 3) ||
            ctype_of(rhs->items.items[0]) != CT_SOCKET ||
            !native_expr_ok(cg, mod, rhs->items.items[0]) ||
            ctype_of(rhs->items.items[1]) != CT_STRING ||
            !native_expr_ok(cg, mod, rhs->items.items[1])) {
            return false;
        }
        if (rhs->items.count == 2) {
            return true;
        }
        return timeout_kw_ok(cg, mod, rhs->items.items[2]);
    }
    /* `accept(s[, timeout=<duration>])`: a Socket and, when present, the SAME
     * `timeout` KWARG-with-a-native-int shape sock_read's/sock_write's own
     * checks above use. */
    if (node_is_accept_call(rhs)) {
        if (ctype_of(rhs->items.items[0]) != CT_SOCKET ||
            !native_expr_ok(cg, mod, rhs->items.items[0])) {
            return false;
        }
        return rhs->items.count == 1 ||
               timeout_kw_ok(cg, mod, rhs->items.items[1]);
    }
    return rhs->items.count == 1 &&
           ctype_of(rhs->items.items[0]) == CT_SOCKET &&
           native_expr_ok(cg, mod, rhs->items.items[0]);
}

/* A bare `sock_send(s, msg[, timeout=<duration>])` statement: a Socket, a
 * str and the optional `timeout` KWARG with a native int, the operand rule
 * the sock_write binding form above applies. */
bool
sock_send_stmt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    if (!node_is_sock_send_call(call) ||
        (call->items.count != 2 && call->items.count != 3) ||
        ctype_of(call->items.items[0]) != CT_SOCKET ||
        !native_expr_ok(cg, mod, call->items.items[0]) ||
        ctype_of(call->items.items[1]) != CT_STRING ||
        !native_expr_ok(cg, mod, call->items.items[1])) {
        return false;
    }
    if (call->items.count == 2) {
        return true;
    }
    return timeout_kw_ok(cg, mod, call->items.items[2]);
}

/* The shape rule for a `tls` bespoke LET/ASSIGN rhs, the TLS
 * twin of socket_park_bind_ok just above and read at the same three places (the
 * LET arm, the ASSIGN arm, and stmt_is_socket_park_bind's two delegating
 * gates).
 *
 * THE KIND DECIDES THE SHAPE, because these five do not share one: the
 * arity and the operand types come from tls_park_kind_of -- the AUTHORITATIVE
 * form, which resolves the callee declaration and reads its registry row, so a
 * user task that merely borrows one of the names reaches its own plain-call
 * path instead of the TLS park emitter. The opaque `@extern` handle operands
 * are not ctype-asserted here: the checker has already held the declaration to
 * the exact C handle type (check_native_park_signature) and a call is bound
 * against that signature, so the only thing left for the gate to judge is
 * whether each argument LOWERS. The `Socket` / `int` / `str` operands ARE
 * asserted, matching socket_park_bind_ok's own posture for the arguments it can
 * name. */
bool
tls_park_bind_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs)
{
    if (!ct_is_native(ctype_of(rhs))) {
        return CG_DECLINE(rhs, "a `tls` result does not lower natively");
    }
    velo_nat_park_t kind = tls_park_kind_of(cg, mod, rhs);
    size_t want;
    cg_ctype_t second;
    /* read_tls/write_tls and handshake_tls may carry one optional extra
     * `timeout=<duration>` KWARG past `want`'s own fixed operands
     * (velo_nat_park_timed_operands) -- the identical shape
     * socket_park_bind_ok's own sock_read/sock_write arms admit, checked the
     * same way just below. */
    switch (kind) {
    case VELO_NAT_PARK_TLS_ACCEPT:
        want = 2;
        second = CT_SOCKET;
        break;
    case VELO_NAT_PARK_TLS_CONNECT:
        want = 3;
        second = CT_SOCKET;
        break;
    case VELO_NAT_PARK_TLS_HANDSHAKE:
        want = 1;
        second = CT_OTHER; /* no second operand */
        break;
    case VELO_NAT_PARK_TLS_READ:
        want = 2;
        second = CT_INT;
        break;
    case VELO_NAT_PARK_TLS_WRITE:
        want = 2;
        second = CT_STRING;
        break;
    case VELO_NAT_PARK_NONE:
    default:
        return CG_DECLINE(rhs, "not a `tls` bespoke operation");
    }
    bool timed = velo_nat_park_timed_operands(kind) == want &&
                 rhs->items.count == want + 1;
    if (rhs->items.count != want && !timed) {
        /* Checker twin: the operation's signature binds exactly `want`
         * operands (typecheck_sig_call.c check_task_sig_call), plus the one
         * `timeout=` keyword check_tls_timed_call (typecheck_call_builtin.c)
         * admits. */
        return CG_CHECKER_BELT(rhs, "a `tls` operation's arity does not match "
                                    "(checker: the operation's signature)");
    }
    /* NOT belts: the two operand tests below are
     * reachable from a checked program. A KEYWORD-spelled operand
     * (`connect_tls(ctx, s, hostname="h")`, `read_tls(c, max=n)`) binds in
     * the checker, but the operand slot here holds the KWARG node, so the
     * test reads a non-native C type and declines. A capability limit. */
    if (want > 1 && ctype_of(rhs->items.items[1]) != second) {
        return CG_DECLINE(rhs, "a `tls` operation's second operand has the "
                               "wrong native type");
    }
    if (kind == VELO_NAT_PARK_TLS_CONNECT &&
        ctype_of(rhs->items.items[2]) != CT_STRING) {
        return CG_DECLINE(rhs, "`connect_tls` wants a str hostname");
    }
    if (timed) {
        const velo_ast_node_t *kw = rhs->items.items[want];
        if (kw->kind != VELO_AST_KWARG || kw->a == NULL) {
            /* Checker twin: check_tls_timed_call (typecheck_call_builtin.c,
             * "timeout requires a duration") refuses any other
             * shape in the extra slot. */
            return CG_CHECKER_BELT(
                rhs, "a timed `tls` operation's timeout operand is not a "
                     "`timeout=` keyword (checker: check_tls_timed_call)");
        }
        if (!timeout_kw_ok(cg, mod, kw)) {
            return CG_DECLINE(
                rhs, "a timed `tls` operation's timeout operand has the "
                     "wrong shape");
        }
    }
    for (size_t i = 0; i < want; i++) {
        if (!native_expr_ok(cg, mod, rhs->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* True if @p a is a park-bearing EXPRESSION a `match` SUBJECT may HOIST --
 * a `tls` row, a socket-park builtin, or a channel `recv`
 * -- vetted by the EXACT SAME shape rule its own
 * LET/ASSIGN binding form goes through (tls_park_bind_ok /
 * socket_park_bind_ok / recv_call_ok), not merely "is this the right kind
 * of call".
 *
 * WHY THIS EXISTS. The two match-scrutinee admission sites
 * (native_async_match_ok and native_stmt_ok's generic MATCH case, both
 * below) exempt these three kinds from native_expr_ok, so a name or kind
 * test alone (node_is_socket_park / node_is_chan_recv, or
 * match_subject_park_kind for `tls`) would leave the call's own OPERANDS
 * unvetted, unlike every OTHER reader of that same call shape. Two
 * consequences: `match sock_read(c, slow(16)):`
 * (a park-bearing ARGUMENT, `slow` a parking task) emitted an implicit
 * function declaration for `velo_user_slow` — uncompilable C, `--emit-c`
 * still exiting 0 — and `match recv(pick(ch)):` (a non-IDENT, side-
 * effecting channel expression `recv_call_ok` exists specifically to
 * refuse) emitted the channel expression THREE TIMES, a silent
 * native/VM DIVERGENCE (the costlier class), while the bind-first spelling
 * of each declines cleanly. The `tls` exemption in this exact condition is
 * covered by the same predicate.
 *
 * `hoisted_async_call_ok` (a sync call to a parking velo task/method)
 * is NOT part of this predicate: it already runs its own full argument
 * fence (call_to_async_ok_ex's arg walk) -- callers test it separately. */
bool
match_subject_park_hoist_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *a)
{
    if (tls_park_kind_of(cg, mod, a) != VELO_NAT_PARK_NONE) {
        return tls_park_bind_ok(cg, mod, a);
    }
    if (node_is_socket_park(a)) {
        return socket_park_bind_ok(cg, mod, a);
    }
    if (node_is_chan_recv(a)) {
        return recv_call_ok(cg, mod, a);
    }
    return false;
}

/* True if @p w is a `while <cond>:` loop that parks on a `recv` each iteration:
 * its first body statement is a recv-bind and the rest is straight-line native
 * — park-free EXCEPT a bounded `send`, which the tail emitter routes through
 * emit_async_send_park as a second resume state — and
 * return-free. The recv-LOOP emitter's shape (its state machine re-enters
 * at the recv on resume, so nothing may precede it). A recv-first loop this
 * refuses is not thereby declined: it lowers as an ordinary park loop when
 * native_park_loop_ok admits it (while_lowers_as_recv_loop). */
bool
while_is_recv_loop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *w)
{
    if (w->kind != VELO_AST_WHILE || w->b == NULL ||
        w->b->kind != VELO_AST_BLOCK || w->b->items.count == 0 ||
        ctype_of(w->a) != CT_BOOL || !native_expr_ok(cg, mod, w->a) ||
        !recv_bind_ok(cg, mod, w->b->items.items[0])) {
        return false;
    }
    /* The rest of the body: ordinary native statements, no further park or
     * return, and no break/continue belonging to THIS loop.
     *
     * The loop-control clause is not decoration. emit_async_recv_park lowers
     * this tail with the SYNC lower_native_stmt inside a goto machine (one
     * exception: a bounded send routes through its park emitter), so
     * there is no enclosing C loop: an own-level `break` emitted straight
     * through becomes a bare `break;` at function scope, which does not
     * compile. It cannot be threaded either — unlike emit_async_loop, this
     * emitter takes no lctx, so there is no label to goto.
     * block_has_own_loop_ctrl stops descending at a nested for/while, so a
     * break belonging to a nested loop (which has its own C loop) is correctly
     * still admitted. */
    for (size_t i = 1; i < w->b->items.count; i++) {
        const velo_ast_node_t *s = w->b->items.items[i];
        /* classify FIRST. Only CG_STMT_CHAN_SEND and
         * CG_STMT_CHAN_CLOSE get their own admission here; every OTHER
         * shape shares the SAME generic decline test applied
         * to anything that is not a send/close -- this tail
         * never distinguishes them from one another, only from send/close,
         * so the switch does not either. The shared case list is explicit
         * (one line per shape) rather than a `default:` so a new shape
         * added to the enum without a decision for THIS tail fails the
         * build, the guard against a bare `close` falling into
         * this same undifferentiated net and being wrongly declined. */
        switch (classify_async_stmt(cg, mod, s)) {
        /* CG_STMT_CHAN_SEND and CG_STMT_CHAN_CLOSE share this body -- both
         * admit through native_stmt_ok ALONE; kept as one merged case
         * (clang-tidy's bugprone-branch-clone) rather than two branches
         * that differ only in prose. */
        case CG_STMT_IO_PARK:
        case CG_STMT_SERVED_PARK:
        case CG_STMT_CHAN_SEND:
            /* A `send` is admitted in the tail — the forwarder / broadcaster
             * shape `while i < k: v = recv(ch); send(out, v); i += 1`,
             * BOTH FORMS:
             *
             * An UNBOUNDED send never parks, so lower_native_stmt emits it as
             * an ordinary tail statement.
             *
             * A BOUNDED send (`Chan(cap)`) is a PARK — a SECOND resume state
             * in the loop body — and the tail emitter routes it through
             * emit_async_send_park (the same emitter every other bounded
             * send uses), parking on a full channel. Lowering it
             * WITHOUT the park would silently lose BACKPRESSURE, observable
             * only in INTERLEAVING: the core channel grows on demand, so
             * nothing was dropped and every value stayed right — the VM
             * interleaved `F S F S F S F S` while the parkless form raced
             * `F F F F S S S S` (value-checking parity probes pass
             * against it). That interleaving is exactly what the
             * order-observing parity case pins. Shape matches the Domain
             * body's own send admission, deliberately: two spellings of
             * one rule is how they drift.
             *
             * native_stmt_ok ALONE is the vetting term, and it is doing real
             * work: it routes both send forms through native_expr_ok on the
             * channel AND the value, which has no arm for a `recv`, an
             * `await` or an async user call — so `send(out, recv(b))` and
             * `send(out, slow(v))` still decline, and a park cannot ride in
             * under the send. */
        case CG_STMT_CHAN_REPLY:
            /* the resource loop's own tail statement,
             * `while True: req = recv(inbox); rep = r.handle(req);
             * reply(inbox, rep)` — a reply never parks, so it is the
             * close's twin here exactly as in the two branch walkers. */
        case CG_STMT_CHAN_CLOSE:
            /* a BARE `close(ch)` in the tail — the owner dropping its own
             * endpoint once it has drained what it needs, e.g. `while i < 1: v
             * = recv(ch); i += 1; close(ch)`
             * (native_recv_loop_tail_bare_close's own shape). It must not fall
             * to the generic check below, where `node_has_async(s)` misreads
             * it, as domain_branch_ok's and async_branch_ok's own close arms
             * document: node_has_async_impl's `count_close` term counts a close
             * as an async construct (so a task whose only async use IS a close
             * still gets the state-machine lowering elsewhere), which this
             * tail's OWN generic check would read as "an async construct buried
             * in the tail" even though a close never parks. `native_stmt_ok`
             * alone is the vetting term — it routes the close through
             * `native_expr_ok` on the channel — same as the `send` case above
             * and the two branch-walker twins; no second resume state is needed
             * since a close needs no park machinery.
             *
             * classify_async_stmt's own CG_STMT_CHAN_CLOSE test
             * (stmt_is_chan_close) matches ONLY the bare statement — a
             * close BURIED one level deeper (`if i == 1: close(ch)`)
             * classifies as CG_STMT_IF here, not this case, and still falls
             * to the generic decline below: review-measured,
             * not merely unreached. Unlike domain_branch_ok/async_branch_ok
             * — which recurse into an `if`'s own branches through
             * native_domain_if_ok / native_async_if_ok and so admit a close
             * buried that way for free — this tail has no such recursion
             * for a park-free `if`, so covering the buried form here would
             * need a real widening (recursing this loop into the `if`'s own
             * branches), not a one-line case. Left for a follow-up; the
             * pinned shape is deliberately the bare one.
             *
             * An escape that owes a Domain join (`print(f()!)` under the
             * pipe latch) refuses SILENTLY: the tail is lowered with
             * lower_native_stmt, which cannot host the join, and the
             * refusal routes the loop to the park loop, whose walker can. */
            if (stmt_has_joining_escape(cg, s) || !native_stmt_ok(cg, mod, s)) {
                return false;
            }
            continue;
        /* Every other shape shares the ONE generic decline test — this
         * tail does not distinguish a PASS from a SLEEP from a bare
         * `spawn` bind from an ordinary statement, only send/close from
         * everything else, so the switch does not manufacture a
         * distinction. `node_has_async`
         * alone already declines the park-bearing shapes (SLEEP,
         * WITH_DOMAIN, the loop shapes, RECV_BIND/DISCARD, SOCKET_PARK_BIND,
         * AWAIT_BIND/EXPR, COMPOUND_AWAIT, SPAWN_BIND -- every one of them
         * is a SYNTACTIC async construct node_has_async_impl already
         * counts); `hoisted_async_call_ok` catches a bare
         * discarded call to a parking task (CG_STMT_HOISTED_CALL_DISCARD,
         * and ASYNC_CALL_BIND/COMPLEX_NONE_CALL by the same syntactic
         * shape reaching native_stmt_ok's own refusal for an unresolved
         * call); `node_has_return`/`block_has_own_loop_ctrl` decline a
         * buried return or an unthreadable break/continue this tail's
         * sync-only emitter cannot lower (CG_STMT_RETURN,
         * CG_STMT_BREAK_CONTINUE, and one buried in CG_STMT_IF/MATCH/etc). */
        case CG_STMT_PASS:
        case CG_STMT_BREAK_CONTINUE:
        case CG_STMT_SLEEP:
        case CG_STMT_CANCEL:
        case CG_STMT_RETURN:
        case CG_STMT_WITH_DOMAIN:
        case CG_STMT_BLOCK:
        case CG_STMT_FAIL:
        case CG_STMT_TRYPROP_ROOT:
        case CG_STMT_SELECT:
        case CG_STMT_IF:
        case CG_STMT_AWAIT_EXPR:
        case CG_STMT_MATCH:
        case CG_STMT_LOOP_COOP:
        case CG_STMT_LOOP_RECV:
        case CG_STMT_LOOP_PARK:
        case CG_STMT_SOCKET_PARK_BIND:
        case CG_STMT_COMPOUND_AWAIT:
        case CG_STMT_SPAWN_BIND:
        case CG_STMT_AWAIT_BIND:
        case CG_STMT_ASYNC_CALL_BIND:
        case CG_STMT_RECV_BIND:
        case CG_STMT_RECV_DISCARD:
        case CG_STMT_COMPLEX_NONE_CALL:
        case CG_STMT_HOISTED_CALL_DISCARD:
        case CG_STMT_PLAIN:
            /* node_has_async_or_call, NOT node_has_async: a
             * sync call to a PARKING task buried in a tail statement (`if v
             * < 0: ... else: w = work(v)`) is invisible to the syntactic
             * walk, so the tail was admitted and SYNC-lowered — an implicit
             * declaration of the callee's plain symbol, uncompilable C with
             * `--emit-c` exiting 0 (CPLX-LOOP-ROOT's class, measured here).
             * Refused, the loop now lowers as an ordinary park loop
             * (while_lowers_as_recv_loop).
             *
             * The SILENT shape tests run before native_stmt_ok: because
             * classify_async_stmt asks this predicate to choose between the
             * two loop emitters, so a refusal here is often "try the park
             * loop", not a decline — native_stmt_ok's CG_DECLINE on, e.g., a
             * Domain-only `spawn` bind would print a false decline in the
             * --why-not-native trace of a program that lowers. */
            if (node_has_async_or_call(cg, mod, s) || node_has_return(s) ||
                stmt_has_joining_escape(cg, s) || block_has_own_loop_ctrl(s) ||
                hoisted_async_call_ok(cg, mod, s) ||
                !native_stmt_ok(cg, mod, s)) {
                return false;
            }
            if (stmt_has_nested_loop_escape(s)) {
                /* the tail lowers with the SYNC emitter, which
                 * cannot reach the recv loop's goto labels. SILENT since
                 * this refusal routes the loop to the ordinary park
                 * loop (while_lowers_as_recv_loop), which threads the jump —
                 * a named decline here printed a false `decline:` for a
                 * program that lowers; a real refusal is named by
                 * native_park_loop_ok. */
                return false;
            }
            continue;
        }
    }
    return true;
}

/* True if @p w is a recv-FIRST, non-coop `while` that the dedicated recv-loop
 * emitter (emit_async_recv_loop) lowers: while_is_recv_loop admits its header
 * and its park-free (bounded-send excepted) tail.
 *
 * a recv-first loop whose tail PARKS (`while running: m = recv(c); r = work(m);
 * send(out, r)` with `work` a parking task) is NOT claimed by the recv-loop
 * shape on syntax alone: the recv-loop claims only what it can lower, and the
 * rest is an ordinary park loop (which lowers a recv at any body position).
 *
 * THE ONE DISPATCH RULE between the two emitters. Every reader (gate and
 * emitter must agree, or a park loop lands in the sync-tail emitter — the
 * segfault native_park_loop_ok's comment records):
 *   - classify_async_stmt (CG_STMT_LOOP_RECV vs CG_STMT_LOOP_PARK) — and
 *     through it domain_branch_ok, async_branch_ok, while_is_recv_loop's own
 *     tail, native_block_park_count, emit_async_scope_mark_fields,
 *     emit_async_branch, emit_native_async_run's top-level statement walk
 *     (codegen_async.c) and task_inst_is_native_impl's top-level admission
 *     (codegen_native.c);
 *   - native_park_loop_ok's recv-loop exclusion;
 *   - native_stmt_ok's WHILE arm.
 */
bool
while_lowers_as_recv_loop(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *w)
{
    return w->kind == VELO_AST_WHILE && !w->flag && w->b != NULL &&
           w->b->kind == VELO_AST_BLOCK && w->b->items.count > 0 &&
           stmt_is_recv_bind(w->b->items.items[0]) &&
           while_is_recv_loop(cg, mod, w);
}

/* True if @p node's subtree contains a `break`/`continue` that belongs to THIS
 * loop level — i.e. one not enclosed by a nested `for`/`while` (which owns its
 * own loop control). A resumable loop lowers to a manual goto-loop, so such a
 * break/continue is emitted as a `goto` to the loop's label; the emitter's
 * IF-routing consults this to send a park-free break-bearing `if` through the
 * goto machine (a real C `if` has no C loop for its `break`). Non-static — the
 * async emitter uses it (codegen_gate_internal.h). */
static velo_ast_visit_t
block_has_own_loop_ctrl_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE) {
        return VELO_AST_VISIT_STOP;
    }
    /* A nested loop captures its own break/continue — stop descending. */
    if (node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) {
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
block_has_own_loop_ctrl(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, block_has_own_loop_ctrl_visit, NULL);
}

/* True if @p node's subtree contains a `continue` for THIS loop level (same
 * descent rule as block_has_own_loop_ctrl, but blind to `break`). The async
 * emitter emits the `_cont` label only when this holds — an unreferenced C
 * label is a -Werror fault, and a loop without a `continue` must stay
 * byte-identical. Non-static (codegen_gate_internal.h). */
static velo_ast_visit_t
block_has_own_continue_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_CONTINUE) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) {
        return VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* block_has_own_loop_ctrl, blind to `break` — the async loop emitter emits the
 * `_cont` label only when a `continue` for this loop is present (an
 * unreferenced label is a -Werror fault; a continue-free loop stays
 * byte-identical). */
static bool
block_has_own_continue(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, block_has_own_continue_visit, NULL);
}

/* True if @p node's subtree holds a BREAK/CONTINUE (matching @p kind) whose
 * text equals (@p label, @p label_len), at ANY depth — directly in @p node,
 * or past any number of nested loops. A pure AST-shape predicate (no cg
 * dependency), so it is the ONE copy for two callers with different
 * questions: codegen_async_branch.c's subtree_targets_this_continue (async's
 * need_cont: every continue there uses a goto, named or not, so this half
 * only needs to catch the ones hidden behind a further nested loop) and
 * subtree_has_named_ctrl_beneath_nested_loop below (the sync backend's own
 * question). Non-static (codegen_gate_internal.h). */
typedef struct {
    velo_ast_kind_t kind;
    const char *label;
    uint32_t label_len;
} subtree_has_named_ctrl_to_q_t;

static velo_ast_visit_t
subtree_has_named_ctrl_to_visit(const velo_ast_node_t *node, void *ctx)
{
    velo_ast_kind_t kind = ((subtree_has_named_ctrl_to_q_t *)ctx)->kind;
    const char *label = ((subtree_has_named_ctrl_to_q_t *)ctx)->label;
    uint32_t label_len = ((subtree_has_named_ctrl_to_q_t *)ctx)->label_len;
    if (label == NULL) {
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind == kind && node->text != NULL &&
        node->text_len == label_len &&
        memcmp(node->text, label, label_len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
subtree_has_named_ctrl_to(const velo_ast_node_t *node, velo_ast_kind_t kind,
                          const char *label, uint32_t label_len)
{
    subtree_has_named_ctrl_to_q_t q = {kind, label, label_len};
    return velo_ast_visit(node, subtree_has_named_ctrl_to_visit, &q);
}

/* subtree_has_named_ctrl_beneath_nested_loop's query and answer. */
typedef struct {
    const subtree_has_named_ctrl_to_q_t *q;
    bool found;
} found_walk_t;

static void
named_ctrl_beneath_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                        uintptr_t tag, void *ctx)
{
    found_walk_t *f = ctx;
    if (node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) {
        const subtree_has_named_ctrl_to_q_t *q = f->q;
        const velo_ast_node_t *body =
            node->kind == VELO_AST_FOR ? node->c : node->b;
        if (subtree_has_named_ctrl_to(body, q->kind, q->label, q->label_len)) {
            f->found = true;
            velo_ast_walk_stop(w);
        }
        return;
    }
    velo_ast_walk_push_children(w, node, tag);
}

/* True if @p node's subtree holds a BREAK/CONTINUE (per @p kind) named
 * @p label that lies BENEATH at least one nested for/while relative to
 * @p node itself. Descends generically (unlike block_has_own_loop_ctrl,
 * which stops at a nested loop to find what belongs to THIS level) until it
 * actually enters a nested FOR/WHILE, at which point everything inside it —
 * any depth further — counts via subtree_has_named_ctrl_to, since all of it
 * lies beneath @p node's own top level either way. Non-static
 * (codegen_gate_internal.h); see its own doc comment there for why the SYNC
 * backend (codegen.c) needs this distinct from
 * subtree_has_named_ctrl_to alone: a match found directly at @p node's own
 * level (not hidden behind a further loop) does NOT need this loop's C label
 * at all, because the emitter lowers it to a literal break;/continue; there
 * — identical to an unnamed one. */
bool
subtree_has_named_ctrl_beneath_nested_loop(const velo_ast_node_t *node,
                                           velo_ast_kind_t kind,
                                           const char *label,
                                           uint32_t label_len)
{
    if (label == NULL) {
        return false;
    }
    subtree_has_named_ctrl_to_q_t q = {kind, label, label_len};
    found_walk_t f = {&q, false};
    if (node != NULL) {
        (void)velo_ast_walk(node, 0, named_ctrl_beneath_step, &f);
    }
    return f.found;
}

/* True when @p root's subtree holds @p needle (pointer identity). */
typedef struct {
    const velo_ast_node_t *needle;
} subtree_holds_q_t;

static velo_ast_visit_t
subtree_holds_visit(const velo_ast_node_t *root, void *ctx)
{
    const velo_ast_node_t *needle = ((subtree_holds_q_t *)ctx)->needle;
    if (root == needle) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_holds(const velo_ast_node_t *root, const velo_ast_node_t *needle)
{
    subtree_holds_q_t q = {needle};
    return velo_ast_visit(root, subtree_holds_visit, &q);
}

static velo_ast_visit_t
plan_jump_unplanned_visit(const velo_ast_node_t *node, void *ctx)
{
    if (node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE) {
        const velo_lang_exit_t *x = cg_gate_plan_exit(ctx, node);
        return x == NULL || x->target == NULL ? VELO_AST_VISIT_STOP
                                              : VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref plan_jump_unplanned (codegen_gate_internal.h). */
bool
plan_jump_unplanned(const cg_t *cg, const velo_ast_node_t *node)
{
    return velo_ast_visit(node, plan_jump_unplanned_visit, (void *)cg);
}

static velo_ast_visit_t
plan_jump_leaves_defer_visit(const velo_ast_node_t *node, void *ctx)
{
    if (node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE) {
        const velo_lang_exit_t *x = cg_gate_plan_exit(ctx, node);
        return x == NULL || x->target == NULL ||
                       (x->in_defer != NULL &&
                        !subtree_holds(x->in_defer, x->target))
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* @ref plan_jump_leaves_defer (codegen_gate_internal.h).
 *
 * THE ONE break/continue EDGE NO WALKER THREADS, read from the exit plan.
 * This replaced block_has_unthreadable_loop_ctrl, which
 * restated the edge structurally per construct: a jump threaded through
 * `if` / `match` / `select` / `with Domain()` (each walker carries the loop
 * context into those bodies and emits the joins and defers the plan lists)
 * and did not through anything else. Since the generator step walker
 * threads `match` arms too (S6), "anything else" was exactly ONE construct:
 * a `defer` body, which runs AT an exit and so cannot be one — a jump in it
 * whose target loop lies outside it. The plan names precisely that edge
 * (its @c in_defer is set and its @c target is not inside that DEFER); the
 * checker rejects it ("'break' inside a defer body", typecheck_stmt.c), so
 * no checked program reaches the decline — it is the checker-less backstop
 * and the one place the rule is written on this side. A jump with NO plan
 * entry counts as unthreadable too: the gate never admits an edge the plan
 * does not vouch for. A jump in a loop opened INSIDE the defer is that
 * loop's own business (its target is inside the DEFER). */
bool
plan_jump_leaves_defer(const cg_t *cg, const velo_ast_node_t *node)
{
    return velo_ast_visit(node, plan_jump_leaves_defer_visit, (void *)cg);
}

typedef struct {
    const cg_t *cg;
    const velo_ast_node_t *st;
    bool owes;
} jump_owes_q_t;

/* The walk's tag is 1 under a FOR / WHILE of @p st's own. */
static void
sync_region_jump_owes_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                           uintptr_t tag, void *ctx)
{
    jump_owes_q_t *q = ctx;
    if (node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE) {
        if (tag == 0) {
            return;
        }
        const velo_lang_exit_t *x = cg_gate_plan_exit(q->cg, node);
        /* A jump the plan does not vouch for owes, conservatively. */
        if (x == NULL || x->target == NULL ||
            (!subtree_holds(q->st, x->target) && cg_exit_owes_join(q->cg, x))) {
            q->owes = true;
            velo_ast_walk_stop(w);
        }
        return;
    }
    bool loop =
        tag != 0 || node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE;
    velo_ast_walk_push_children(w, node, loop ? 1 : 0);
}

/* @ref sync_region_jump_owes_join (codegen_gate_internal.h). @p in_loop: a
 * FOR / WHILE of @p st's own lies between @p node and @p st — a jump the
 * walker never sees as its own statement (one directly in a park-free `if` /
 * `match` is walked: emit_async_branch routes those on
 * block_has_own_loop_ctrl). */
static bool
sync_region_jump_owes_join_r(const cg_t *cg, const velo_ast_node_t *st,
                             const velo_ast_node_t *node, bool in_loop)
{
    jump_owes_q_t q = {cg, st, false};
    if (node != NULL) {
        (void)velo_ast_walk(node, in_loop ? 1 : 0, sync_region_jump_owes_step,
                            &q);
    }
    return q.owes;
}

bool
sync_region_jump_owes_join(const cg_t *cg, const velo_ast_node_t *st)
{
    return sync_region_jump_owes_join_r(cg, st, st, false);
}

/* A minimal chain of enclosing loop LABELS, walked by
 * stmt_has_nested_loop_escape: does a named break/continue in a statement leave
 * it through a loop nested in it? (A coop crossing is admitted: the walker
 * charges the crossed loops' budget on the jump, lower_coop_crossing_charge in
 * codegen_async_branch.c.) */
typedef struct coop_chain {
    const struct coop_chain *parent;
    const char *label;
    uint32_t label_len;
} coop_chain_t;

static bool
coop_chain_has_label(const coop_chain_t *chain, const char *label,
                     uint32_t label_len)
{
    for (; chain != NULL; chain = chain->parent) {
        if (chain->label != NULL && chain->label_len == label_len &&
            memcmp(chain->label, label, label_len) == 0) {
            return true;
        }
    }
    return false;
}

static bool nested_loop_escape_r(const velo_ast_node_t *node,
                                 const coop_chain_t *chain);

typedef struct {
    const coop_chain_t *chain;
    bool found;
} loop_escape_q_t;

/* The generic descent loops; only a nested loop recurses, which the nesting
 * budget bounds. */
static void
nested_loop_escape_step(velo_ast_walk_t *w, const velo_ast_node_t *node,
                        uintptr_t tag, void *ctx)
{
    loop_escape_q_t *q = ctx;
    if ((node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE) &&
        node->text != NULL) {
        q->found = q->chain != NULL &&
                   !coop_chain_has_label(q->chain, node->text, node->text_len);
    } else if (node->kind == VELO_AST_FOR || node->kind == VELO_AST_WHILE) {
        coop_chain_t frame = {q->chain, node->label, node->label_len};
        q->found = nested_loop_escape_r(
            node->kind == VELO_AST_FOR ? node->c : node->b, &frame);
    } else {
        velo_ast_walk_push_children(w, node, tag);
        return;
    }
    if (q->found) {
        velo_ast_walk_stop(w);
    }
}

/* stmt_has_nested_loop_escape's walk: a generic descent in which a nested
 * loop pushes its own label before its body, counting a
 * named jump only once at least one loop of @p node's own is on @p chain —
 * a named jump reached with no loop in between is the walker's own
 * CG_STMT_BREAK_CONTINUE / block_has_own_loop_ctrl business, unchanged. */
static bool
nested_loop_escape_r(const velo_ast_node_t *node, const coop_chain_t *chain)
{
    loop_escape_q_t q = {chain, false};
    if (node != NULL) {
        (void)velo_ast_walk(node, 0, nested_loop_escape_step, &q);
    }
    return q.found;
}

/* @ref stmt_has_nested_loop_escape (codegen_gate_internal.h). */
bool
stmt_has_nested_loop_escape(const velo_ast_node_t *node)
{
    return nested_loop_escape_r(node, NULL);
}

/* @ref loop_lowers_resumable (codegen_gate_internal.h). */
bool
loop_lowers_resumable(const cg_t *cg, uint16_t mod, const velo_ast_node_t *loop)
{
    if (node_has_async_or_call(cg, mod, loop)) {
        return true;
    }
    /* Only the walker lowers a `d.cancel()` (its CANCEL arm) and an escape
     * whose exit owes a Domain join (a park). The join is read off the exit
     * plan of the declaration in scope; with none, every escape would count
     * as leaving. */
    assert(cg_decline_scope_decl() != NULL || cg->cur_native_task != NULL);
    bool walked = stmt_holds_cancel(loop) || stmt_has_joining_escape(cg, loop);
    if (!walked && !stmt_has_nested_loop_escape(loop)) {
        return false;
    }
    /* Over a lazy generator or a File such a loop takes the walker's own arm
     * for that head (emit_async_lazy_for / emit_async_file_for), the one a
     * parking body takes, with the plan's lazy level and the escapes' joins
     * a parking body's. */
    if (loop->kind == VELO_AST_FOR && walked &&
        (node_is_file_for(loop) ||
         (loop->b != NULL && native_gen_lazy_callee(loop->b, NULL) != NULL))) {
        return true;
    }
    /* A park-free loop a labelled jump leaves, or one holding a `d.cancel()`
     * or a joining escape, lowers resumably only when it CAN: a `while`, or
     * a `for` over a resumable range or indexed collection (or, for the
     * walked kinds, a lazy generator or a File, above). Any other iterable
     * lowers SYNC, and the jump out of it is the sync lowerer's goto into
     * the walker's loop (lower_native_stmt's BREAK / CONTINUE arm reads
     * cg->sync_outer_lctx); a cancel or a joining escape in it declines. The
     * resumable shapes keep their resumable lowering, so a program that lowered
     * before is byte-identical. */
    return loop->kind != VELO_AST_FOR ||
           for_range_resumable_ok(cg, mod, loop) ||
           for_indexed_resumable_ok(cg, mod, loop, /*hoist_ok=*/true);
}

/* A `coop while <cond>: <body>` lowered as one self-looping cooperative-yield
 * state (the native OP_COOP_TICK): the condition is a side-effect-free
 * native BOOL (emitted at the pre-guard and the back-edge), and the body
 * parks are re-entered mid-body on wake. @p in_domain selects the BODY gate
 * exactly as native_park_loop_ok does — and with it the admitted park set:
 * inside a `with Domain()` the body is domain-valid (domain_branch_ok, so
 * spawn+await lower against the nursery), elsewhere async-valid
 * (async_branch_ok: sleep / socket / recv / nested-if/match/coop, no nursery).
 * Every escape the body holds is the exit plan's, and the
 * walker threads each one: a `return` (emit_async_branch's
 * RETURN arm, the same edge a plain park loop's return takes), and a
 * break/continue in the body, in `if`s, `match` / `select` arms and Domain
 * bodies, including a NAMED one that crosses this loop's boundary to an
 * outer loop (the jump CHARGES each crossed coop loop's
 * reduction, lower_coop_crossing_charge; the yield comes at the next coop
 * back-edge check).
 * The one edge no walker threads — a jump leaving a defer body — is
 * plan_jump_leaves_defer's decline. Admits EXACTLY what emit_async_loop's
 * coop path handles. */
bool
native_coop_while_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *w,
                     bool in_domain)
{
    if (w->kind != VELO_AST_WHILE || !w->flag || w->b == NULL ||
        w->b->kind != VELO_AST_BLOCK || ctype_of(w->a) != CT_BOOL ||
        !native_expr_ok(cg, mod, w->a)) {
        return false;
    }
    bool body_ok = in_domain ? domain_branch_ok(cg, mod, w->b)
                             : async_branch_ok(cg, mod, w->b);
    if (!body_ok) {
        return false;
    }
    if (plan_jump_leaves_defer(cg, w->b)) {
        if (plan_jump_unplanned(cg, w->b)) {
            /* No plan entry: not checker drift (an earlier cg_fail, an
             * OOM plan build), so a plain decline, never an abort. */
            return CG_DECLINE(w, "the exit plan has no entry for a "
                                 "break/continue in this loop");
        }
        /* Checker twin: typecheck_stmt.c:2657 / :2706 (labelled). */
        return CG_CHECKER_BELT(w, "the exit plan has a break/continue in this "
                                  "`coop` loop that leaves a defer body (no "
                                  "walker threads that edge; the checker "
                                  "rejects it)");
    }
    return true;
}

/* The RANGE shape a `for` needs to be a native RESUMABLE loop (coop or plain
 * park-bearing): the iterable is a RANGE with native int bounds and any int
 * step (the persisted loop var as index). `start` is read once at setup (any
 * native expr). `stop` may be an int literal, a bare name, or a COMPUTED
 * expression: a bare name is re-read inline each iteration, so it must NOT be
 * reassigned by the body (else it desyncs from the VM, which materialises the
 * range once); a computed bound is instead evaluated ONCE into a persisted
 * temp (range_resumable_computed_stop), so it is immune to body mutation and
 * needs no such check. A literal step fixes the direction of the head and
 * back-edge tests (range_step_literal_sign); any other step is evaluated ONCE
 * into its own persisted temp, checked for zero, and its sign read at run
 * time. Independent of what the body PARKS on — the caller applies its own body
 * gate (async_branch_ok for a coop loop or a top-level plain park-loop,
 * domain_branch_ok in a Domain). */
bool
for_range_resumable_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_FOR || n->b == NULL || ctype_of(n->b) != CT_RANGE ||
        !native_range_ok(cg, mod, n)) {
        return false;
    }
    size_t na = n->b->items.count;
    const velo_ast_node_t *stop_e = n->b->items.items[na >= 2 ? 1 : 0];
    /* A bare-name stop is re-read inline; a computed one goes through the
     * once-evaluated temp, so only the bare-name case needs the no-reassign
     * guard. */
    return stop_e->kind != VELO_AST_IDENT ||
           !velo_ast_subtree_writes_name(n->c, stop_e->text, stop_e->text_len);
}

/* @ref coop_for_iter_ctype_ok (codegen_gate_internal.h). The one admitted-ctype
 * test; the gate (the coop path's for_indexed_resumable_ok, the plain sync
 * `for`'s iter_ok, AND native_comprehension_ok — all THREE admitted the
 * identical ctype set independently until ITER-ARRAY folded them together),
 * the emitter's branch selections, the lazy generator's indexed-for, and
 * collect_resumable_loop_temps' index minting all consult it, so they never
 * drift. Three independent copies of one set is exactly the drift shape this
 * comment warns about, and it already bit once: ITER-ARRAY's own first pass
 * added CT_ARRAY to the coop predicate and to native_stmt_ok's copy but missed
 * native_comprehension_ok's, over-declining `[x for x in <Array>]` while the
 * equivalent `for x in <Array>: ...` statement lowered — caught in review,
 * not by the suite (a comprehension the gate declines still runs correctly
 * on the VM, so nothing failed).
 *
 * The INDEXED (non-range) iterables a `coop for` lowers: a CT_LIST_I64 (any
 * list element type — List[int] int slot, List[float] bit-reinterpret,
 * List[str]/List[struct] by-pointer, via lower_list_elem_read) and a CT_STRING
 * (each char a fresh 1-char string via velo_cgstr_char). Both are driven by a
 * synthetic index and length-checked via `->velo__len` — identical machinery
 * apart from the element bind. A Set (CT_SET_I64/CT_SET_STR/CT_SET_STRUCT)
 * iterates EXACTLY as a list: it shares the velo_list_i64 storage
 * (velo__items/velo__len, insertion order), and lower_list_elem_read binds each
 * element by the set's element type — so the list machinery covers it with no
 * new element bind. (This was deferred until a set could be BUILT in an async
 * prologue, which now lowers.)
 *
 * A DICT (CT_DICT_SI/CT_DICT_II/CT_DICT_STRUCT) iterates its KEYS, which the
 * plain `for` has always done. It needed exactly one emitter change, and the
 * LIFT named it rather than reasoning finding it: the keys live in
 * `velo__keys`, not `velo__items`, so the C did not compile
 * (`'velo_cgdict' has no member named 'velo__items'`). `->velo__len` is shared,
 * and a key sits in the same int64 slot shape as an element, so every other
 * arm of lower_list_elem_read — float reinterpret, tuple deref, by-pointer
 * cast — applies unchanged; only the ARRAY and the type field differ
 * (rtype->key, not rtype->elem).
 *
 * A rank-1 ARRAY/TENSOR (CT_ARRAY, ITER-ARRAY) is
 * the one member here whose element does NOT sit in an int64 slot: it is
 * WIDENED from the raw storage format through the per-dtype accessor
 * (`velo_cgarray_get_f64`/`_i64`, dtype.h's class rule — array_accessor and
 * array_dtype_name pick the pair, one site, same as the checker's
 * array_elem_type and the VM's velo_lang_array_get). lower_list_elem_read's
 * ARRAY arm returns that call instead of an `arr[idx]` slot read; the length
 * it is checked against is axis 0 (`velo__shape[0]`, `len()`'s own rule for an
 * Array — NOT `velo__len`, which the block does not have), so the two coop
 * emitter sites that name a length field (emit_coop_cond and the lazy
 * generator's step-fn emitter) each learn a per-ctype field name rather than
 * hardcoding `velo__len`. Rank > 1 never reaches here: the checker's
 * iter_elem_type refuses it before either backend sees a `for`.
 *
 * Widening THIS predicate widens all SEVEN readers together, which is the
 * point of it being one: the coop gate (via for_indexed_resumable_ok), the
 * coop emitter's two branch selections, the LAZY generator's indexed-for,
 * collect_resumable_loop_temps' synthetic index, and (since ITER-ARRAY folded
 * their independent copies of this same ctype set into a call here) the plain
 * sync gate's iter_ok AND native_comprehension_ok. The lazy generator's dict
 * case declined before this and lowers after — same one-line widening, so
 * it gets its own pin rather than riding the coop one. */
bool
coop_for_iter_ctype_ok(cg_ctype_t ct)
{
    return ct == CT_LIST_I64 || ct == CT_STRING || ct == CT_SET_I64 ||
           ct == CT_SET_STR || ct == CT_SET_STRUCT || ct == CT_DICT_SI ||
           ct == CT_DICT_II || ct == CT_DICT_STRUCT || ct == CT_ARRAY;
}

/* @ref cg_iter_changed_fault (codegen_gate_internal.h). */
const char *
cg_iter_changed_fault(cg_ctype_t ct)
{
    switch (ct) {
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
        return "VELO_LANG_FAULT_DICT_CHANGED_SIZE";
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
        return "VELO_LANG_FAULT_SET_CHANGED_SIZE";
    default:
        return NULL;
    }
}

/* @ref for_iter_hoists (codegen_gate_internal.h). */
bool
for_iter_hoists(const velo_ast_node_t *fornode)
{
    return fornode != NULL && fornode->kind == VELO_AST_FOR &&
           fornode->b != NULL && fornode->items.count == 0 &&
           fornode->b->kind != VELO_AST_IDENT &&
           coop_for_iter_ctype_ok(ctype_of(fornode->b));
}

/* The NON-range shape a resumable `for` needs to lower natively: an iterable
 * of an admitted indexed ctype (coop_for_iter_ctype_ok). A bare NAME is
 * re-read each iteration exactly as the range path re-reads its bounds, so the
 * body must not reassign that name (which would desync the re-read from the
 * VM's once-materialised iterable). Any other expression (@p hoist_ok) is
 * evaluated once into a persisted field — for_iter_hoists. The loop var holds
 * the element; a synthetic persisted index (collect_resumable_loop_temps)
 * drives iteration. */
/* Is `for` @p n's target the very name it iterates (`for s in s:`)? The
 * target's first store rebinds the iterable, so the bare-name re-read of a
 * resumable loop must not be used. */
static bool
for_target_is_iter(const velo_ast_node_t *n)
{
    return n->b != NULL && n->b->kind == VELO_AST_IDENT &&
           n->text_len == n->b->text_len &&
           memcmp(n->text, n->b->text, n->b->text_len) == 0;
}

bool
for_indexed_resumable_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         bool hoist_ok)
{
    if (n->kind != VELO_AST_FOR || n->b == NULL || n->items.count > 0 ||
        !coop_for_iter_ctype_ok(ctype_of(n->b))) {
        /* `items.count > 0` is a MULTI-TARGET `for k, v in d`, and refusing it
         * here is load-bearing. This walker never inspects items, and the
         * multi-target guard admits that form over a DICT, which
         * coop_for_iter_ctype_ok also admits; the value bind would be SILENTLY
         * DROPPED — `v` declared, persisted and read, never assigned — a wrong
         * ANSWER, not a crash (coop at task level, coop in a Domain, a lazy
         * generator body, a parking loop). ONE point covers all three routes:
         * native_coop_for_ok, native_park_loop_ok and the lazy walker gate all
         * come through here. Plain `for k, v in d` is unaffected — it never
         * uses this walker. */
        return false;
    }
    if (for_iter_hoists(n)) {
        /* any OTHER expression (a call, a method call, a slice, a
         * comprehension, a field read, a literal) is evaluated ONCE, before
         * the loop, into the persisted field for_iter_field_name names — the
         * VM's own once-materialised iterable — and the loop re-reads that
         * field. Only the async loop emitter (emit_async_loop) and the
         * lazy generator walker (velo__gitr<ri>, any iterable but a
         * comprehension) own such a field, so any other caller passes
         * @p hoist_ok = false and keeps the bare-name rule. The iterable must
         * not itself park: its setup runs once, outside every resume state, so
         * a park there has nowhere to resume. */
        if (!hoist_ok) {
            return false;
        }
        /* A LAZY generator pull is not a container to evaluate once:
         * hoisting it would materialise the generator EAGERLY, a semantics
         * change (side-effect interleaving, an unbounded generator). Silent
         * here: a park-free loop over one lowers SYNC
         * (loop_lowers_resumable); a PARKING loop over one
         * declines through the caller's generic "not at a top-level park
         * position" rule, as before this widening. */
        const velo_ast_node_t *lcall = NULL;
        if (native_gen_lazy_callee(n->b, &lcall) != NULL) {
            return false;
        }
        if (node_has_async_or_call(cg, mod, n->b)) {
            return CG_DECLINE(n->b, "the iterable of a resumable `for` cannot "
                                    "itself park (an async call): it is "
                                    "evaluated once before the loop, outside "
                                    "every resume state");
        }
        return cg_comp_of(n->b, NULL) != NULL
                   ? native_comprehension_ok(cg, mod, n->b)
                   : native_expr_ok(cg, mod, n->b);
    }
    if (!native_expr_ok(cg, mod, n->b)) {
        return false;
    }
    /* The loop target rebinds the name too (`for s in s:`). */
    return !for_target_is_iter(n) &&
           !velo_ast_subtree_writes_name(n->c, n->b->text, n->b->text_len);
}

/* A `coop for <v> in <iter>: <body>` lowered as one self-looping
 * cooperative-yield state. A resumable RANGE (for_range_resumable_ok, loop var
 * as index) or a resumable INDEXED list/string/set (for_indexed_resumable_ok,
 * element var + synthetic index) + the coop flag; its escapes are the
 * plan's and the walker's, exactly as native_coop_while_ok's (a `return`, a
 * crossing named jump, the defer-body decline). @p
 * in_domain selects the BODY gate (domain-valid vs async-valid) exactly as
 * native_coop_while_ok. Admits EXACTLY what emit_async_loop's coop path
 * handles. */
bool
native_coop_for_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                   bool in_domain)
{
    if (!n->flag) {
        return false;
    }
    if (node_is_chan_for(n)) {
        /* the loop-head recv park plus the per-pass yield
         * (emit_async_chan_for); the channel rules are chan_for_ok's */
        if (!chan_for_ok(cg, mod, n)) {
            return false;
        }
    } else if (!for_range_resumable_ok(cg, mod, n) &&
               !for_indexed_resumable_ok(cg, mod, n, /*hoist_ok=*/true)) {
        /* NAME THE CAUSE, not the family. Three distinct rules refuse here and
         * a single message could only be right about one of them — the
         * XG3 funnel-split lesson:
         * a bare NAME the body reassigns was being told it was not a bare
         * name. The order matches the walker's own tests, so the reason
         * printed is the one that actually fired.
         *
         * Reported HERE rather than inside for_indexed_resumable_ok because
         * that one sits in an `||` with the range walker: a range coop-for
         * fails the indexed test on its way to succeeding, and annotating
         * there would print a decline for a shape that lowers. */
        if (n->items.count > 0) {
            return CG_DECLINE(n, "a `coop for` cannot bind two targets "
                                 "(`for k, v in d`) — the resumable walker "
                                 "carries one loop variable, and admitting "
                                 "the pair silently dropped the VALUE bind");
        }
        if (n->b != NULL && ctype_of(n->b) == CT_FILE) {
            return CG_DECLINE(
                n, "a `coop for` over a File does not lower natively "
                   "(docs/iterators.md ITER-FILE): only the plain "
                   "`for line in f:` has a file-loop emitter, and the "
                   "File classifiers key on the loop not being `coop`");
        }
        const velo_ast_node_t *lcall = NULL;
        if (n->b != NULL && native_gen_lazy_callee(n->b, &lcall) != NULL) {
            return CG_DECLINE(n, "a `coop for` over a lazy generator does not "
                                 "lower natively — evaluating it once into a "
                                 "persisted temp would materialise it "
                                 "EAGERLY");
        }
        if (n->b != NULL && n->b->kind != VELO_AST_IDENT) {
            /* a non-name iterable of an admitted ctype is
             * hoisted (for_iter_hoists) — reaching here means its own
             * expression does not lower (named above, by native_expr_ok /
             * native_comprehension_ok), or its ctype is not one the
             * resumable walker indexes. */
            return CG_DECLINE(n, "a `coop for` iterable must be a range(...) "
                                 "call written in the header, or a native "
                                 "List/Set/Dict/str/Array expression (one "
                                 "that is not a name is evaluated once into "
                                 "a persisted temp)");
        }
        if (n->b != NULL &&
            velo_ast_subtree_writes_name(n->c, n->b->text, n->b->text_len)) {
            return CG_DECLINE(n, "a `coop for` body cannot reassign the name "
                                 "it iterates — the loop RE-READS that name "
                                 "each iteration, so rebinding it would "
                                 "desync from the VM's once-materialised "
                                 "iterable");
        }
        return CG_DECLINE(n, "this `coop for` iterable does not lower "
                             "natively (range(...) in the header, or a bare "
                             "name of a List/Set/Dict/str)");
    }
    bool body_ok = in_domain ? domain_branch_ok(cg, mod, n->c)
                             : async_branch_ok(cg, mod, n->c);
    if (!body_ok) {
        return false;
    }
    if (plan_jump_leaves_defer(cg, n->c)) {
        if (plan_jump_unplanned(cg, n->c)) {
            /* No plan entry: not checker drift (an earlier cg_fail, an
             * OOM plan build), so a plain decline, never an abort. */
            return CG_DECLINE(n, "the exit plan has no entry for a "
                                 "break/continue in this loop");
        }
        /* Checker twin: typecheck_stmt.c:2657 / :2706 (labelled). */
        return CG_CHECKER_BELT(n, "the exit plan has a break/continue in this "
                                  "`coop` loop that leaves a defer body (no "
                                  "walker threads that edge; the checker "
                                  "rejects it)");
    }
    return true;
}

/* A plain (non-coop) `for`/`while` whose body PARKS each iteration — a
 * resumable goto-loop with no budget yield (emit_async_loop's plain path). A
 * range `for` (for_range_resumable_ok) or a bool-condition `while`; a `return`
 * (valued or bare, top-level or nested in an `if` arm) is
 * admitted, and the one break/continue edge no walker threads (a jump
 * leaving a defer body, plan_jump_leaves_defer) is not. @p in_domain selects
 * the BODY
 * gate — and with it the
 * admitted park set: inside a `with Domain()` the body is domain-valid
 * (domain_branch_ok, so spawn+await lower against the nursery), while at the
 * top level / an async branch the body is async-valid (async_branch_ok: sleep /
 * socket / recv / nested-if, but NOT spawn/await — there is no nursery). A
 * recv-loop (a recv-first while with a park-free tail,
 * while_lowers_as_recv_loop) and a coop loop (flag) are handled by their own
 * gates, so this excludes them; a recv-first while whose tail parks is an
 * ordinary park loop here.
 *
 * The return admission: this goto-loop is a manual resumable
 * state machine, so a `return` inside it is nothing but an ordinary escape
 * from the enclosing async body — the SAME edge a `return` directly in a
 * Domain body or an async branch already takes, and the two body gates
 * (domain_branch_ok / async_branch_ok) already vet a statement-level `return`
 * at whatever depth the async WALKER visits it (their own per-statement
 * RETURN arms, and — for a domain-owner loop — emit_async_branch's own
 * RETURN arm which joins every open Domain before the exit jump, exactly as
 * a `break`/`continue` crossing a Domain boundary already does). This
 * function therefore adds no `node_has_return` blanket refusal on top of the
 * body gate's answer. The plan_jump_leaves_defer check is not redundant: unlike
 * `return`, a break/continue leaving a `defer` body still has no goto
 * target (the checker rejects it; this is the checker-less backstop). */
bool
native_park_loop_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    bool in_domain)
{
    if (n->flag) {
        return false; /* a coop loop has its own gate */
    }
    /* A recv-FIRST while is the recv-LOOP's shape: while_is_recv_loop gates it
     * and emit_async_recv_loop lowers it. The body gates admit a standalone
     * recv, so the exclusion must be explicit, because the EMITTER dispatches
     * on syntax: emit_async_branch sees WHILE + recv-first and routes to
     * emit_async_recv_loop, whose body tail is lowered with the SYNC
     * lower_native_stmt. A second recv in that tail then SEGFAULTED the
     * compiler (lower_native_stmt has no recv arm), and a `send` in it emitted
     * the cap-ignoring raw send — VM 0 against native 42 under Chan(cap=1). The
     * exclusion covers only the loops the recv-loop emitter actually takes —
     * the SAME predicate both dispatchers ask, so a loop excluded here is
     * exactly one they route away from this function's emitter and vice versa.
     * */
    if (while_lowers_as_recv_loop(cg, mod, n)) {
        return false;
    }
    const velo_ast_node_t *body = NULL;
    if (node_is_chan_for(n)) {
        /* `for x in ch`, a loop-head recv park; emit_async_loop's
         * channel arm. The element/operand rules are chan_for_ok's. */
        if (!chan_for_ok(cg, mod, n)) {
            return false;
        }
        body = n->c;
    } else if (node_is_file_for(n)) {
        /* `for line in f`: emit_async_file_for reads the File at each loop
         * head, so the name must keep naming it. */
        if (n->b->kind != VELO_AST_IDENT ||
            velo_ast_subtree_writes_name(n->c, n->b->text, n->b->text_len)) {
            return CG_DECLINE(n, "a parking `for` over a File needs a File "
                                 "name the body does not rebind");
        }
        body = n->c;
    } else if (n->kind == VELO_AST_FOR && n->b != NULL &&
               native_gen_lazy_callee(n->b, NULL) != NULL) {
        /* A LAZY generator pull whose consumer body parks
         * (emit_async_lazy_for): the instance persists in the task frame
         * (the gen plan's `async-frame` storage), stepped once per pass at
         * the loop top. The pull half is the sync site's own gate
         * (native_gen_pull_ok); the body is vetted below like any park
         * loop's. One loop variable: a multi-target `for a, b in g()` has
         * no lazy arm natively anywhere. */
        const velo_ast_node_t *lcall = NULL;
        const velo_ast_node_t *lgen = native_gen_lazy_callee(n->b, &lcall);
        if (n->items.count > 0) {
            return CG_DECLINE(n, "a parking lazy generator pull cannot bind "
                                 "two targets (`for a, b in g()`)");
        }
        if (!native_gen_pull_ok(cg, mod, n, lcall, lgen)) {
            return false; /* named by native_gen_pull_ok */
        }
        if (cg_gen_is_fallible(lgen)) {
            /* The pull's own `!` (keyed on the iterable) propagates from
             * above the loop (emit_async_lazy_for), where the walk takes the
             * resume states the plan numbers at the iterable: a join per
             * Domain it leaves. A missing plan entry declines. */
            if (cg_gate_plan_exit(cg, n->b) == NULL) {
                return CG_DECLINE(n, "a fallible parking lazy generator pull "
                                     "(`for v in g()!`) whose `!` has no "
                                     "exit-plan entry");
            }
        }
        body = n->c;
    } else if (n->kind == VELO_AST_FOR) {
        /* A resumable range (loop var as index) OR a resumable indexed
         * list/string/set (element var + synthetic index) — the same two shapes
         * the coop gate admits and emit_async_loop lowers; here the body parks
         * instead of yielding on a budget. */
        if (!for_range_resumable_ok(cg, mod, n) &&
            !for_indexed_resumable_ok(cg, mod, n, /*hoist_ok=*/true)) {
            /* Not this shape — silently (codegen_native.c's
             * top-level `||` chain tries this gate on EVERY `for`, so a
             * named decline here printed for programs that lower). A
             * park-free `for` a labelled jump leaves does not need this
             * shape at all: with a non-resumable iterable it lowers SYNC
             * and the jump is the sync lowerer's goto into the walker's
             * loop (loop_lowers_resumable). */
            return false;
        }
        body = n->c;
    } else if (n->kind == VELO_AST_WHILE) {
        if (ctype_of(n->a) != CT_BOOL || !native_expr_ok(cg, mod, n->a)) {
            return CG_DECLINE(n, "a parking `while` condition is not a native "
                                 "bool expression");
        }
        body = n->b;
    } else {
        return false;
    }
    bool body_ok = in_domain ? domain_branch_ok(cg, mod, body)
                             : async_branch_ok(cg, mod, body);
    if (!body_ok) {
        return CG_DECLINE(n, "the body of this parking loop does not lower "
                             "natively");
    }
    if (plan_jump_leaves_defer(cg, body)) {
        if (plan_jump_unplanned(cg, body)) {
            /* No plan entry: not checker drift (an earlier cg_fail, an
             * OOM plan build), so a plain decline, never an abort. */
            return CG_DECLINE(n, "the exit plan has no entry for a "
                                 "break/continue in this loop");
        }
        /* Checker twin: typecheck_stmt.c:2657 / :2706 (labelled). */
        return CG_CHECKER_BELT(n,
                               "the exit plan has a break/continue in this "
                               "park loop that leaves a defer body (no walker "
                               "threads that edge; the checker rejects it)");
    }
    return true;
}

/* A block whose statements are each straight-line native, EXCEPT a `sleep`
 * park, a channel `send` or a standalone `recv` (both parks in their own
 * right), a bare channel `close` (stmt_is_chan_close —
 * NOT a park, unlike its neighbours here; see domain_branch_ok's twin arm
 * for why it still needs its own arm rather than the generic fallback), or
 * a nested park-bearing `if` (recursion) — an async `if` branch (then/else)
 * or a coop loop body, plus a `with Domain()` (slice 4 — its own nursery,
 * vetted by native_domain_ok; Domains do not NEST, so this is only ever one
 * outside any other). Any OTHER async construct — await / spawn / socket, a
 * coop loop, a match or a loop with a park — rejects, so it stays boxed (a
 * later increment). Admits EXACTLY what emit_async_branch lowers. */
bool
async_branch_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *block)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return CG_DECLINE(block, "not a block");
    }
    for (size_t i = 0; i < block->items.count; i++) {
        const velo_ast_node_t *s = block->items.items[i];
        switch (classify_async_stmt(cg, mod, s)) {
        case CG_STMT_SLEEP:
            if (!native_stmt_ok(cg, mod, s)) {
                return false; /* the duration must be a native int */
            }
            continue;
        case CG_STMT_IF:
            /* Unlike domain_branch_ok's CG_STMT_IF arm, EVERY `if` here goes
             * through native_async_if_ok, park-free or not -- that recurses
             * into async_branch_ok on its own branches, which for a
             * park-free if reaches the exact same CG_STMT_PLAIN admission a
             * park-free if would get here directly; verified equivalent,
             * kept unconditional (a structural difference
             * from domain_branch_ok, not a bug). */
            if (!native_async_if_ok(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_MATCH:
            /* classify_async_stmt's CG_STMT_MATCH fires for every `match`
             * (see its own doc) -- same re-check as CG_STMT_IF above. A
             * nested match whose arm bodies park — the walker lowers it via
             * emit_async_match; native_async_match_ok vets its shape. A
             * park-free match falls to this function's own ordinary native
             * fallback below (the shared `case` block a few lines down).
             * A park-free match a labelled jump leaves through a nested
             * loop is walked by emit_async_match too. */
            if (cg_match_walks(cg, mod, s)) {
                if (!native_async_match_ok(cg, mod, s, /*in_domain=*/false)) {
                    return false;
                }
                continue;
            }
            if (!native_stmt_ok(cg, mod, s) || node_has_async(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_LOOP_COOP:
            /* A nested coop loop — the walker lowers it via
             * emit_async_coop_loop; its own gate vets its shape. */
            if (!(s->kind == VELO_AST_WHILE
                      ? native_coop_while_ok(cg, mod, s, /*in_domain=*/false)
                      : native_coop_for_ok(cg, mod, s,
                                           /*in_domain=*/false))) {
                return false;
            }
            continue;
        case CG_STMT_LOOP_RECV:
            /* A nested channel recv-loop — the walker lowers it via
             * emit_async_recv_loop; while_is_recv_loop vets its shape. */
            if (!while_is_recv_loop(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_LOOP_PARK:
            /* A plain (non-coop) for/while whose BODY parks each iteration,
             * nested inside an `if` arm, a `match` arm or another loop body —
             * THE MISSING TWIN: domain_branch_ok has carried this
             * arm since CPLX-LOOP-ROOT, and the two gates vet the same
             * emit_async_branch walker, so its absence here was not a
             * narrower POLICY but a hole: `while i < 3: c = accept(s)`
             * lowered at a task's top level (task_inst_is_native_impl's
             * top_level_park term asks native_park_loop_ok directly) and
             * declined the moment it moved into an arm, as "an async
             * construct not at a top-level park position". The nesting is
             * forced in the programs that want it — unwrapping `listen()`'s
             * `Socket ! IoError` with a `match` puts the accept loop inside
             * an arm.
             *
             * THE EMITTER NEEDED NOTHING, established by lifting this fence
             * in a throwaway copy and EMITTING (CLAUDE.md's rule) rather than
             * by reading it: emit_async_branch already routes a park-bearing
             * loop to emit_async_loop wherever it meets one, and
             * native_block_park_count already sums a nested loop's body parks
             * through the same recursion. */
            if (!native_park_loop_ok(cg, mod, s, /*in_domain=*/false)) {
                /* native_park_loop_ok names its OWN refusals (a buried
                 * break/continue, a non-bool `while` condition, a channel
                 * `for`'s operand), but an unsupported `for` iterable still
                 * returns a bare `false` from deeper in it — the "try next
                 * shape" disjunction trap --why-not-native's design note
                 * names. So this arm names the family for whichever reached
                 * here unnamed. */
                return CG_DECLINE(
                    s, "this park loop does not lower inside a branch -- a "
                       "break/continue the emitter cannot thread, or an "
                       "unsupported loop header");
            }
            continue;
        case CG_STMT_SOCKET_PARK_BIND:
            /* `c = accept(s)` / `msg = sock_recv(c)` — an fd park, lowered by
             * emit_async_socket_park through the walker. native_stmt_ok vets
             * the socket-arg shape. See stmt_is_socket_park_bind's own doc
             * for the sibling reader (domain_branch_ok). */
            if (!native_stmt_ok(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_WITH_DOMAIN:
            /* A `with Domain()` in a loop body or async branch (slice 4):
             * vetted by native_domain_ok exactly as at the top level, and
             * lowered by emit_async_branch's WITH arm through the shared
             * emit_async_domain_block. Domains do not NEST — domain_branch_ok
             * rejects a WITH — so this only ever admits a Domain that is
             * outside any other. */
            if (!native_domain_ok(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_BLOCK:
            /* domain_branch_ok's BLOCK arm's twin — a desugared BLOCK
             * (with-file, or a destructuring unpack whose rhs is itself
             * fallible; see that arm's own doc) spliced in here too, one level
             * below an async `if` branch or a coop loop body rather than a
             * Domain body. Recursing into THIS function keeps the two gates the
             * exact pair emit_async_branch's own unconditional BLOCK arm needs.
             * */
            if (!async_branch_ok(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_RECV_BIND:
            /* A STANDALONE recv in an async `if` branch or a coop loop body —
             * see domain_branch_ok's twin arm. */
            if (!recv_bind_ok(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_RECV_DISCARD:
            /* A bare, DISCARDED recv in an async `if` branch or a coop loop
             * body, with no enclosing Domain at all — see
             * domain_branch_ok's twin arm for the full reasoning.
             * emit_async_branch lowers both through the one discard arm. */
            if (!recv_discard_ok(cg, mod, s)) {
                return false;
            }
            continue;
        /* CG_STMT_CHAN_SEND and CG_STMT_CHAN_CLOSE share this body -- both
         * admit through native_stmt_ok ALONE; kept as one merged case
         * (clang-tidy's bugprone-branch-clone) rather than two branches
         * that differ only in prose. */
        case CG_STMT_IO_PARK:
        case CG_STMT_SERVED_PARK:
        case CG_STMT_CHAN_SEND:
            /* A NESTED send in an async `if` branch or a coop loop body —
             * see domain_branch_ok's twin arm; emit_async_branch lowers both
             * through the one send arm. */
        case CG_STMT_CHAN_REPLY:
            /* a reply in an async branch — the close's twin
             * (never parks; vetted by native_stmt_ok's reply arm). */
        case CG_STMT_CHAN_CLOSE:
            /* A bare `close(ch)` in an async `if` branch or a coop loop
             * body, with no enclosing Domain at all —
             * see domain_branch_ok's twin arm for the full reasoning: the
             * generic node_has_async(s) fallback misreads a close as an
             * unhandled park (node_has_async_impl's count_close term),
             * though it never actually parks. emit_async_branch lowers
             * both this arm's shape and domain_branch_ok's through the
             * same unconditional close arm. */
            if (!native_stmt_ok(cg, mod, s)) {
                return false;
            }
            continue;
        case CG_STMT_ASYNC_CALL_BIND:
            /* A sync-call-to-async ROOT in a loop body or an async branch
             * (CPLX-LOOP-ROOT): the same admission as the task-top and
             * Domain-body positions — call_to_async_ok is the one
             * authority — and the same emitter arm lowers it
             * (emit_async_branch's binding chain, which every context
             * this gate serves walks through). An INADMISSIBLE async
             * call refuses here with call_to_async_ok's own named
             * declines rather than falling through to the sync arm.
             * classify_async_stmt restricts this shape to LET/ASSIGN, so
             * @p s->b is the decoded rhs. */
            if (!async_call_bind_type_ok(cg, mod, s) ||
                !call_to_async_ok(cg, mod, s->b)) {
                return false;
            }
            continue;
        case CG_STMT_HOISTED_CALL_DISCARD:
            /* a bare DISCARDED call to a parking velo task in a
             * loop body or an async branch (CPLX-LOOP-ROOT) — the twin of
             * the LET/ASSIGN arm just above, and the same emitter walk
             * lowers both (emit_async_branch's EXPR_STMT arm).
             * classify_async_stmt already ran hoisted_async_call_ok to
             * produce this shape. */
            continue;
        case CG_STMT_SELECT:
            /* a FUTURELESS select (only a `readable` arm, maybe
             * a `timeout`) needs no nursery — it parks on its socket and its
             * own deadline — so it is admitted here through
             * native_select_ok (arm bodies judged by THIS walker,
             * in_domain=false) and lowered by emit_async_branch's one SELECT
             * arm (lower_native_select), exactly as inside a Domain. A select
             * over futures needs a Domain's nursery, which this no-nursery
             * context never has. */
            if (!select_is_futureless(s)) {
                return CG_DECLINE(s, "a `select` over futures lowers only "
                                     "inside a `with Domain()` body");
            }
            if (!native_select_ok(cg, mod, s, /*in_domain=*/false)) {
                return false;
            }
            continue;
        case CG_STMT_TRYPROP_ROOT:
            /* classify_async_stmt claims a TRYPROP-wrapped
             * sync-call-to-async root (`r: T = f() !` / a bare discarded
             * `f() !`) into THIS shape before async_stmt_binding's
             * CG_STMT_ASYNC_CALL_BIND arm ever sees it (that arm's own
             * test requires a bare CALL rhs, never a TRYPROP) — so the
             * admission decision for such a root in a loop body / async
             * branch has to be made HERE, through the same shared
             * predicate the task-top statement walk uses
             * (stmt_is_async_call_root, codegen_classify_await.c), not by
             * falling into the generic plain-statement admission below. Without
             * this: native_stmt_ok's own LET/TRYPROP arm
             * (native_tryprop_root_ok) ADMITS the shape by calling
             * call_to_async_ok itself, and node_has_async (unlike the emitter's
             * own node_has_async_or_call) never flags a bare call as async — so
             * the fallback below silently admitted a shape this walker's
             * emitter (emit_async_branch_plain_stmt, codegen_async_branch.c)
             * has no machinery for, and its own node_has_async_or_call
             * catch-all failed it with ZERO
             * --why-not-native lines. Decline it here instead, by name.
             * The REVIEW for this fix found the identical gap one level
             * inward — domain_branch_ok's own CG_STMT_TRYPROP_ROOT arm,
             * for this shape nested in a loop/if INSIDE a `with
             * Domain()` — and it was WORSE there: the gate admitted it
             * with no check at all, and the walker's hoist/rewrap/
             * escape-join composition evaluated the wrapped call as a
             * plain expression with no spawn, emitting C that does not
             * compile ("implicit declaration of function") rather than
             * merely declining. That arm has the same
             * stmt_is_async_call_root guard. Every TRYPROP root whose
             * operand tryprop_park_operand admits is now hoisted and
             * admitted by the stmt_tryprop_park_prop check below. What
             * still reaches this decline is only what that predicate
             * refuses — a runtime="complex" `@extern`, which keeps its
             * binding-only, task-top rule. */
            /* a `!` whose operand PARKS (a sync call to a
             * parking task, or a fallible park builtin) is hoisted by the
             * walker's TRYPROP arm (emit_async_tryprop_hoist_open) and then
             * propagates as an ordinary `!` — admitted in every context. */
            if (stmt_tryprop_park_prop(cg, mod, s) != NULL) {
                if (!native_stmt_ok(cg, mod, s)) {
                    return false;
                }
                continue;
            }
            if (stmt_is_async_call_root(cg, mod, s)) {
                return CG_DECLINE(
                    s, "a TRYPROP-wrapped sync-call-to-async root over a "
                       "runtime=\"complex\" @extern does not lower inside a "
                       "loop body or an async branch -- only the task's own "
                       "top level admits it");
            }
            /* An ordinary (non-async-callee) `!` root needs no Domain
             * either -- falls through to the same plain-statement
             * admission as PASS/BREAK/CONTINUE/RETURN/FAIL below. */
            /* FALLTHROUGH */
        /* Every shape below this point needs a Domain's nursery to mean
         * anything (spawn/await bind a future, a
         * compound-await parks on one, the GIR1 None-complex-call shape
         * dispatches through one) and so is CHECKER-REFUSED outside a
         * `with Domain()` — this function's whole reason to exist is the
         * NO-NURSERY context, so none of them can actually reach here.
         * They fall to
         * the same "anything else must be straight-line native" bottom
         * check this shares, with no decline message of their own, since this
         * function never sees them in practice. PASS/BREAK/CONTINUE/RETURN/
         * FAIL need no Domain and fall here for the same reason they
         * always have: outside a Domain there is no nursery to orphan a
         * child in, so a bare escape is just an ordinary sync
         * return/fail/tryprop — ADMIT it exactly as any other native
         * statement. (A select is not among them: its own arm, above
         * the TRYPROP one.) */
        case CG_STMT_PASS:
        case CG_STMT_BREAK_CONTINUE:
        case CG_STMT_CANCEL:
        case CG_STMT_RETURN:
        case CG_STMT_FAIL:
        case CG_STMT_AWAIT_EXPR:
        case CG_STMT_COMPOUND_AWAIT:
        case CG_STMT_SPAWN_BIND:
        case CG_STMT_AWAIT_BIND:
        case CG_STMT_COMPLEX_NONE_CALL:
        case CG_STMT_PLAIN:
            if (!walked_plain_stmt_ok(cg, mod, s)) {
                return false;
            }
            continue;
        }
    }
    return true;
}

/* @ref walked_plain_stmt_ok (codegen_gate_internal.h). */
bool
walked_plain_stmt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    /* A RETURN (or the TRYPROP_ROOT fall-through) whose `!` operand parks is
     * hoisted by the walker: the one park it holds is that operand, so
     * node_has_async must not refuse it. */
    if (stmt_tryprop_park_prop(cg, mod, st) != NULL) {
        return native_stmt_ok(cg, mod, st);
    }
    return native_stmt_ok(cg, mod, st) && !node_has_async(cg, mod, st);
}

/* A top-level `if`/`elif`/`else` whose branches are native (recursing through
 * elif / a nested if). Its branch bodies go through async_branch_ok, so they
 * admit what that admits — a `sleep` park, a channel send or standalone recv,
 * and since slice 4 a `with Domain()`. A park inside a loop or match within a
 * branch still declines (boxes) — a later increment. Admits EXACTLY what
 * emit_async_if lowers. */
bool
native_async_if_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_IF || ctype_of(n->a) != CT_BOOL ||
        (!hoisted_async_call_ok(cg, mod, n) &&
         stmt_tryprop_park_prop(cg, mod, n) == NULL &&
         !native_expr_ok(cg, mod, n->a))) {
        return false;
    }
    if (!async_branch_ok(cg, mod, n->b)) {
        return false;
    }
    if (n->c == NULL) {
        return true;
    }
    if (n->c->kind == VELO_AST_IF) {
        return native_async_if_ok(cg, mod, n->c); /* elif */
    }
    return async_branch_ok(cg, mod, n->c); /* else block */
}

/* A `match` over an INT, ENUM, STR, List[int], Dict[str,int], ERROR-UNION,
 * SUM, PROTOCOL, TUPLE or concrete STRUCT subject (cg_goto_match_subject_ok)
 * whose arm bodies may PARK — the async emitter (emit_async_match) lowers it as
 * a goto machine. A strict subset of the sync MATCH gate (native_stmt_ok's
 * MATCH case), DELEGATING to the SAME per-subject pattern gates so async admits
 * EXACTLY the shape sync lowers: an int subject (literal / or / wildcard /
 * capture), an enum subject (enum-member literal / or / wildcard), a str
 * subject (string-literal / or / wildcard, value-compared), a List[int] subject
 * (wildcard / a whole capture / a fixed-length sequence of int literals /
 * captures / wildcards),
 * a Dict[str,int] subject (wildcard / a mapping of str keys to int literal /
 * capture / wildcard values), or an error-union subject (destructuring error
 * arms + a trailing ok capture/wildcard — the fallible-builtin handling shape;
 * parks in the OK arm are what let a server `match listen(p)` then `accept`
 * natively). The one difference from sync is that arm bodies are vetted by a
 * BRANCH gate (a sleep or nested park is admitted) rather than native_block_ok.
 * @p in_domain selects which — the same knob native_park_loop_ok and the coop
 * gates carry: inside a `with Domain()` the arms are domain-valid
 * (domain_branch_ok, so a spawn/await/recv in an arm lowers against the
 * nursery), elsewhere async-valid (async_branch_ok: sleep / socket / send /
 * recv, but no spawn or await — there is no nursery). A sum or protocol
 * subject's arms test the tag and bind like the sync any-arm
 * (lower_goto_any_arm_test), a heterogeneous-tuple subject's like the sync
 * tuple arm (lower_goto_tuple_arm_test). A CONCRETE-STRUCT subject tests like
 * a sum's without the tag (lower_goto_any_arm_test, tagged false). */
/* @ref cg_goto_match_subject_ok (codegen_gate_internal.h). */
bool
cg_goto_match_subject_ok(cg_ctype_t st)
{
    return st == CT_INT || st == CT_FLOAT || st == CT_BOOL || st == CT_ENUM ||
           st == CT_STRING || st == CT_LIST_I64 || st == CT_DICT_SI ||
           st == CT_DICT_II || st == CT_DICT_STRUCT || st == CT_ERRUNION ||
           st == CT_SUM || st == CT_PROTOCOL || st == CT_STRUCT ||
           st == CT_TUPLE;
}

/* @ref cg_goto_match_arm_ok (codegen_gate_internal.h). */
bool
cg_goto_match_arm_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *m,
                     const velo_ast_node_t *arm)
{
    cg_ctype_t st = ctype_of(m->a);
    const struct velo_lang_type *opt_payload = NULL;
    bool opt = cg_match_opt_subject(m->a, &opt_payload, &st);
    if (native_match_arm_dead(arm)) {
        return true;
    }
    if (st == CT_DICT_STRUCT && !native_dict_subject(m->a, st)) {
        /* only a composite-keyed Dict has a goto-form arm test */
        return CG_DECLINE(arm, "a match on a struct-keyed Dict does not "
                               "lower in a parking body");
    }
    if (opt &&
        (cg_opt_arm_takes_whole(arm->a) || velo_ast_pattern_is_none(arm->a))) {
        return true; /* `case None:`, `_`, the whole `T | None` */
    }
    bool pat_ok =
        st == CT_STRING     ? native_str_pattern_ok(cg, mod, arm->a)
        : st == CT_ENUM     ? native_enum_pattern_ok(cg, mod, arm->a)
        : st == CT_LIST_I64 ? native_list_pattern_ok(cg, mod, arm->a)
        : st == CT_ERRUNION
            ? native_eu_pattern_ok(cg, mod, arm->a,
                                   m->a->rtype != NULL ? m->a->rtype->sdecl
                                                       : NULL)
        : native_dict_subject(m->a, st)
            ? native_dict_pattern_ok(cg, mod, arm->a, m->a)
        : (st == CT_SUM || st == CT_PROTOCOL || st == CT_STRUCT)
            ? native_any_pattern_ok(cg, mod, arm->a)
        : st == CT_TUPLE ? native_tuple_pattern_ok(cg, mod, arm->a)
                         : native_scalar_pattern_ok(cg, mod, arm->a, st);
    /* A bare capture binds the whole cell: the sync gate's rule. */
    if (!pat_ok && (st == CT_SUM || st == CT_PROTOCOL) && arm->a != NULL &&
        arm->a->kind == VELO_AST_PATTERN &&
        arm->a->aux == VELO_AST_PAT_CAPTURE) {
        pat_ok = arm->a->rtype != NULL &&
                 ctype_of_type(tsubst_resolve(arm->a->rtype)) == st;
    }
    /* A concrete-struct subject (no tag): the sync gate's two extra rules. */
    if (st == CT_STRUCT) {
        if (!pat_ok) {
            pat_ok = cg_struct_capture_ok(m->a, arm->a);
        }
        if (pat_ok && !cg_struct_arm_names_subject(cg, mod, m->a, arm->a)) {
            return CG_DECLINE(arm, "this `match` arm's struct pattern names a "
                                   "different struct than the subject's type — "
                                   "it can never match");
        }
    }
    return pat_ok;
}

bool
native_async_match_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                      bool in_domain)
{
    if (n->kind != VELO_AST_MATCH) {
        return false;
    }
    /* A parking `tls` subject, a socket-park builtin, or a channel `recv` — ALL
     * THREE VETTED by match_subject_park_hoist_ok (it runs each kind's own
     * LET/ASSIGN argument-shape rule, not just a name/kind test) — or a SYNC
     * CALL to a parking velo task (hoisted_async_call_ok, which already runs
     * its own full argument fence) rides the hoist; every other subject must be
     * an ordinary native expression. Every exemption here is the SAME one the
     * sync MATCH arm carries (codegen_gate_stmt.c's generic MATCH case), and
     * deliberately not wider: the generator twin (native_gen_match_ok) keeps
     * the bare native_expr_ok test, so any hoist declines there —
     * emit_gen_match's step fn has no resume-state counter to hoist into. */
    if (!match_subject_park_hoist_ok(cg, mod, n->a) &&
        !hoisted_async_call_ok(cg, mod, n) && !native_expr_ok(cg, mod, n->a)) {
        return false;
    }
    cg_ctype_t st = cg_match_subject_ctype(n->a);
    if (!cg_goto_match_subject_ok(st)) {
        return CG_DECLINE(n, "a parking `match` (or one a break/continue "
                             "leaves) over a subject of this type does not "
                             "lower natively");
    }
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *arm = n->items.items[i];
        if (!cg_goto_match_arm_ok(cg, mod, n, arm)) {
            return false;
        }
        if (arm->b != NULL &&
            (ctype_of(arm->b) != CT_BOOL || !native_expr_ok(cg, mod, arm->b))) {
            return false;
        }
        if (!(in_domain ? domain_branch_ok(cg, mod, arm->c)
                        : async_branch_ok(cg, mod, arm->c))) {
            return false;
        }
    }
    return true;
}
