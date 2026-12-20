/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_net.c
 * @brief C backend, async lowering: the socket and tls park emitters.
 *
 * The accept / connect / read / write socket parks with their timeout
 * unions, and the tls parks.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/ipc.h" /* VELO_IPC_FRAME_MAX, baked into a sock_send fault */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h" /* opt_cname_buf */
#include "velo/lang/faultmsg.h" /* fault rows baked into emitted literals */
#include "velo/lang/native.h"
#include "velo/lang/type.h" /* velo_lang_type fields */

/* Emit one `sock_recv(c)` park into @p dest / @p nm (the binding
 * form, and the hoisted `match` SUBJECT form, the socket twin of
 * emit_async_tls_park_into's dest/nm split): poll the fd, park on it
 * (VELO_TASK_IO_WAIT, re-entering this state) until readable, then run the op
 * into the destination. @p site is the node a failure is reported against; @p
 * rhs is the call itself. Sockets are always fallible, so it bails to terminate
 * on a pending / new fault. Shared by the flat top-level loop, the walker, and
 * (through @p dest) a `match` subject hoist.
 *
 * `sockarg` is evaluated from source EXACTLY ONCE, on the park's first entry
 * (`!velo__t->velo__acc_armed`), and persisted into `velo__t->velo__acc_ sock`
 * for the retry poll's re-entries to read back, the same idea and reason
 * emit_async_socket_read_park_into's own doc comment gives:
 * `socket_park_bind_ok` does not restrict this operand to a bare name, so
 * `sock_recv(pick(i))` would otherwise re-run its source expression on every
 * not-yet-readable re-entry. `velo__acc_armed` is cleared the moment the op
 * resolves (success or fault) so a LATER, unrelated accept/sock_recv in the
 * same task captures its own fresh operand. */
void
emit_async_socket_park_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *task,
                            const velo_ast_node_t *site,
                            const velo_ast_node_t *rhs, const char *dest,
                            const char *nm, uint32_t nl, const local_set_t *all,
                            int *state)
{
    /* @p rhs is a required, non-NULL param now (both callers -- the binding
     * wrapper below and the `match` subject hoist -- resolve it before this
     * is ever reached); the gate admits only shapes that guarantee it. @p
     * site is the binding park_dest spells the destination by. */
    assert(rhs != NULL);
    assert(!node_is_accept_call(rhs));
    const velo_ast_node_t *sockarg = rhs->items.items[0];
    cg_resume_state(cg, state, rhs, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, rhs, -1);
    /* Bail if a preceding fallible op (e.g. listen/connect) already faulted,
     * before dereferencing a possibly-NULL socket. Emitted AFTER the label —
     * the robust placement, since it covers
     * every entry into the label and not only a first arrival. */
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__acc_armed) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_sock = "));
    cx_push(cg, fn, lower_native_expr(cg, mod, sockarg));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_armed = true;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "int velo__pr = (velo__t->velo__acc_sock != NULL "
                        "&& velo__t->velo__acc_sock->fd >= 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "                    ? velo_ipc_poll_in(velo__t->"
                        "velo__acc_sock->fd, 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "                    : -1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr < 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__acc_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                     velo_lang_fault_text(VELO_LANG_FAULT_SOCKET_POLL_FAILED)));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr == 0) {\n"));
    cg->indent++;
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "return VELO_TASK_IO_WAIT(velo__self, "
                        "velo__t->velo__acc_sock->fd, "
                        "VELO_IO_READ);\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* Readable: run the op into the destination, then clear the capture --
     * unconditionally, whether the op itself reports success or failure --
     * so a later accept/sock_recv call re-captures its own operand. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn,
            cx_text(cg, " = velo_cg_sock_recv(velo__arena, velo__t->"
                        "velo__acc_sock, velo__err);\n"));
    /* On a failed recv the bound local is NULL; bail before the
     * straight-line ops that follow it dereference it. Not a park guard — the
     * same emitted test serving a different purpose. */
    emit_fault_bail_if_latched(cg, fn, task);
}

/* The ordinary `<name> = sock_recv(c)` BINDING form:
 * decode the LET/ASSIGN target and hand it to emit_async_socket_park_into
 * with dest == NULL, exactly as emit_async_tls_park wraps
 * emit_async_tls_park_into. `st` is the LET/ASSIGN binding (rhs = the socket
 * call). */
void
emit_async_socket_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task, const velo_ast_node_t *st,
                       const local_set_t *all, int *state)
{
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    /* The gate admits only the simple-binding shapes async_stmt_binding
     * decodes; fail loudly if that ever drifts rather than lower a blind rhs.
     */
    if (!async_stmt_binding(st, &nm, &nl, &rhs) || rhs == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED, "unsupported socket-park binding");
        return;
    }
    emit_async_socket_park_into(cg, fn, mod, task, st, rhs, /*dest=*/NULL, nm,
                                nl, all, state);
}

/* The `IoError{path: "", code: <code>}` error-union LITERAL a timed accept
 * lands when its deadline passes before a peer connects
 * (VELO_ERROR_SOCKET_ACCEPT_TIMEOUT) or the take finds the process or the
 * system out of descriptors or buffers (VELO_ERROR_SOCKET_ACCEPT, read at run
 * time from @p code) -- the
 * accept twin of lower_sock_read_timeout_union just below, and the C-backend
 * twin of the VM's `vm_sock_ioerror`. */
static cx_node_t *
lower_sock_accept_timeout_union(cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *rhs, const char *code)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    const velo_ast_node_t *ed = rhs->rtype->sdecl;
    cx_push(cg, seq,
            cx_textf(cg,
                     "){ .velo__is_err = 1, .velo__err = (velo_cgproto){%d, ",
                     struct_index(cg, ed)));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, ed->mod_id, ed, "velo_new_",
                         NULL, 0, NULL));
    cx_push(cg, seq,
            cx_textf(cg,
                     "(velo__arena, velo_cgstr_lit(velo__arena, \"\", 0), "
                     "(int64_t)%s)} }",
                     code));
    return seq;
}

/* The name a socket/TLS fault TEXT gives the called operation. The VM names a
 * socket builtin from the call's spelling (compiler.c name_is; the socket
 * builtins are ambient, so they cannot be aliased) and a TLS read/write from
 * the call's RECORDED TYPES -- `read_tls_bytes` vs `read_tls`, whatever the
 * binding is called (vm_ops_io.inc via VELO_TLS_STEP_IS_BYTES;
 * compiler.c tls_park_call_is_bytes). Native derives the TLS name the same
 * way, through the same predicate (velo_ast_tls_call_is_bytes), so
 * `read_tls_bytes as rb` and `tls.read_tls_bytes(...)` name the fault
 * "read_tls_bytes()" on both backends. Any other call reads its
 * own spelling. Returns a static string or the call's borrowed lexeme through
 * @p len. */
static const char *
fault_op_name(const velo_ast_node_t *call, velo_nat_park_t kind, int *len)
{
    const char *n = NULL;
    if (kind == VELO_NAT_PARK_TLS_HANDSHAKE) {
        n = "handshake_tls";
    } else if (kind == VELO_NAT_PARK_TLS_READ) {
        n = velo_ast_tls_call_is_bytes(call, false) ? "read_tls_bytes"
                                                    : "read_tls";
    } else if (kind == VELO_NAT_PARK_TLS_WRITE) {
        n = velo_ast_tls_call_is_bytes(call, true) ? "write_tls_bytes"
                                                   : "write_tls";
    }
    if (n != NULL) {
        *len = (int)strlen(n);
        return n;
    }
    *len = (int)call->a->text_len;
    return call->a->text;
}

/* The `timeout=` value @p e of a socket, TLS or timed recv call as two C
 * locals, `int64_t velo__ctimeout` and `bool velo__cnone`, None meaning no
 * deadline (velo/lang/io_timeout.h). @p e NULL is the absent keyword: @p dflt,
 * a literal ms, or None when @p dflt is NULL. An int, an `int | None` (its
 * record read once) or the literal None. @p pad is the statements' extra
 * indent. */
void
emit_timeout_operand(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *e, const char *dflt,
                     const char *pad)
{
    const struct velo_lang_type *t =
        e != NULL ? tsubst_resolve(e->rtype) : NULL;
    char oname[VELO_CG_OPT_NAME_BUF];
    cx_push(cg, fn, cx_indent(cg));
    if (e == NULL || e->kind == VELO_AST_NONE) {
        bool none = e != NULL || dflt == NULL;
        cx_push(cg, fn,
                cx_textf(cg, "%sint64_t velo__ctimeout = %s;\n", pad,
                         none ? "0" : dflt));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "%sbool velo__cnone = %s;\n", pad,
                         none ? "true" : "false"));
        return;
    }
    if (t != NULL && t->kind == VELO_LT_OPTIONAL) {
        if (!opt_cname_buf(cg, t, oname, sizeof oname)) {
            cg_fail(cg, e, VELO_CG_UNSUPPORTED,
                    "an `int | None` timeout could not be named natively");
            return;
        }
        cx_push(cg, fn, cx_textf(cg, "%s%s velo__copt = (", pad, oname));
        cx_push(cg, fn, lower_native_expr(cg, mod, e));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%sint64_t velo__ctimeout = velo__copt.velo__value;\n",
                         pad));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "%sbool velo__cnone = !velo__copt.velo__present;\n",
                         pad));
        return;
    }
    cx_push(cg, fn, cx_textf(cg, "%sint64_t velo__ctimeout = (", pad));
    cx_push(cg, fn, lower_native_expr(cg, mod, e));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "%sbool velo__cnone = false;\n", pad));
}

/* An untimed write's default as emit_timeout_operand's literal. */
#define CG_STR_(x) #x
#define CG_STR(x) CG_STR_(x)
#define CG_WRITE_DEFAULT_TIMEOUT CG_STR(VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS)
/* An untimed connect's default, the same way. */
#define CG_CONNECT_DEFAULT_TIMEOUT CG_STR(VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS)
/* The bad-timeout test of the locals emit_timeout_operand declared. */
#define CG_BAD_TIMEOUT_TEST                                                    \
    "if (!velo__cnone && !velo_lang_timeout_ok(velo__ctimeout)) {\n"
/* The absolute deadline of the same locals, armed now. */
#define CG_TIMEOUT_DEADLINE                                                    \
    "velo_lang_timeout_deadline_ns(velo__cnone, velo__ctimeout, "              \
    "velo_clock_now_ns())"

/* The message text of a bad `timeout=` fault, the C twin of the VM's
 * VELO_LANG_FAULT_IO_TIMEOUT_FMT (faultmsg.h)
 * (vm_ops_io.inc: accept, sock_read[_bytes], sock_write[_bytes],
 * read/write_tls[_bytes]). The name is the operation CALLED
 * (fault_op_name). Without the text the stderr fault line carried none where
 * the VM's did. @p kind is the call's TLS park kind (any other value for the
 * socket builtins). @p pad is the statement's extra indent. */
static cx_node_t *
bad_timeout_msg(cg_t *cg, const velo_ast_node_t *call, velo_nat_park_t kind,
                const char *pad)
{
    int nl = 0;
    const char *nm = fault_op_name(call, kind, &nl);
    return cx_textf(cg,
                    "%svelo_cgmsg(\"" VELO_LANG_FAULT_IO_TIMEOUT_FMT "\");\n",
                    pad, nl, nm);
}

/* Emit one `<name> = accept(s[, timeout=<duration>])` park (an absent keyword
 * is None, no deadline): the SAME poll-then-park preamble/capture idiom as
 * emit_async_socket_park_into just above (velo__acc_sock/velo__acc_armed, the
 * capture-once idiom), but three things differ, mirroring
 * emit_async_socket_read_park_into's own three-way split from its untimed
 * sibling. (1) `timeout` is captured
 * and validated from source EXACTLY ONCE, on the park's first entry
 * (`!velo__t->velo__acc_armed`), before the fd is ever touched -- a bad
 * timeout must fault immediately, never block waiting on a peer that has
 * nothing to say about it (the C-backend twin of vm.c's VELO_OP_SOCK_ACCEPT
 * ordering). (2) the bound local is an error-union `Socket ! IoError`, not a
 * plain Socket: a deadline passing is the EXPECTED half here -- constructed
 * inline (there is no per-program EU wrapper for accept the way
 * velo_cgsock_read_eu is for sock_read, since the SUCCESS half is
 * velo_cg_sock_accept_try's return wrapped into the union's
 * `.velo__ok` slot). A take that fails because the process or the system is
 * out of descriptors or buffers is the `IoError` VALUE
 * VELO_ERROR_SOCKET_ACCEPT; a peer that went away before it was taken sends
 * the task back to waiting; any other accept(2) failure faults through
 * `*velo__err`.
 * (3) the not-ready branch arms `velo__t->velo__acc_deadline` once (0 = not
 * yet armed) and re-checks it by WALL CLOCK on every re-entry -- the same
 * "store an absolute deadline, re-derive the remaining budget on resume"
 * idiom emit_async_socket_read_park_into already uses for velo__read_
 * deadline. A separate function rather than a branch inside emit_async_
 * socket_park_into, matching this file's existing precedent of one emitter
 * per distinct call shape (emit_async_socket_read_park_into's own doc
 * comment names the same precedent for the identical reason). */
void
emit_async_socket_accept_timeout_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *site, const velo_ast_node_t *rhs, const char *dest,
    const char *nm, uint32_t nl, const local_set_t *all, int *state)
{
    assert(rhs != NULL);
    const velo_ast_node_t *sockarg = rhs->items.items[0];
    const velo_ast_node_t *timeoutarg =
        rhs->items.count == 2 ? rhs->items.items[1]->a : NULL;
    cg_resume_state(cg, state, rhs, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, rhs, -1);
    emit_fault_bail_if_latched(cg, fn, task);
    /* Capture sock/timeout EXACTLY ONCE -- see the doc comment above, the
     * identical shape emit_async_socket_read_park_into's own
     * comment explains. A bad timeout is a fault, checked here before the fd
     * is ever polled and before velo__acc_armed is set, so a fault never
     * leaves a half-captured operand set behind. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__acc_armed) {\n"));
    cg->indent++;
    emit_timeout_operand(cg, fn, mod, timeoutarg, NULL, "");
    /* An absent or literal-None timeout is "no deadline": nothing to test. */
    if (timeoutarg != NULL && timeoutarg->kind != VELO_AST_NONE) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, CG_BAD_TIMEOUT_TEST));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, bad_timeout_msg(cg, rhs, VELO_NAT_PARK_NONE, "    "));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_sock = "));
    cx_push(cg, fn, lower_native_expr(cg, mod, sockarg));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_deadline =\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    " CG_TIMEOUT_DEADLINE ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_armed = true;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "int velo__pr = (velo__t->velo__acc_sock != NULL "
                        "&& velo__t->velo__acc_sock->fd >= 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "                    ? velo_ipc_poll_in(velo__t->"
                        "velo__acc_sock->fd, 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "                    : -1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr < 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__acc_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__acc_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                     velo_lang_fault_text(VELO_LANG_FAULT_SOCKET_POLL_FAILED)));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* Take the peer first: one that went away before it was taken (code -1)
     * counts as not ready, so the task waits again under the same deadline. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int64_t velo__acode = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "struct velo_lang_socket *velo__apeer = NULL;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr > 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg,
                    "    velo__apeer = velo_cg_sock_accept_try(velo__sockets, "
                    "velo__t->velo__acc_sock, &velo__acode, velo__err);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    if (velo__acode < 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "        velo__pr = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    }\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr == 0) {\n"));
    cg->indent++;
    /* The deadline is already armed by the capture block above (its one
     * arming site); re-check it by wall clock on every re-entry -- see the
     * function's own doc comment. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint64_t velo__anow = velo_clock_now_ns();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__anow >= velo__t->velo__acc_deadline) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = "));
    cx_push(cg, fn,
            lower_sock_accept_timeout_union(
                cg, mod, rhs, "VELO_ERROR_SOCKET_ACCEPT_TIMEOUT"));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "uint32_t velo__arem = (uint32_t)((\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    velo__t->velo__acc_deadline - velo__anow + "
                        "999999ULL) / 1000000ULL);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__arem == 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__arem = 1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    /* `timeout=None` armed UINT64_MAX: park with no timer. */
    cx_push(cg, fn,
            cx_text(cg, "return velo__t->velo__acc_deadline == UINT64_MAX\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    ? VELO_TASK_IO_WAIT(velo__self, "
                        "velo__t->velo__acc_sock->fd, VELO_IO_READ)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    : VELO_TASK_IO_WAIT_TIMEOUT(velo__self, "
                        "velo__t->velo__acc_sock->fd, VELO_IO_READ, "
                        "velo__arem);\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    /* Taken: clear the deadline for hygiene (never stale for a LATER,
     * unrelated timed accept in the same task); exhaustion is the
     * VELO_ERROR_SOCKET_ACCEPT value, any other failure already faulted
     * through *velo__err as the untimed form's call does. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__acc_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__acode != 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = "));
    cx_push(cg, fn,
            lower_sock_accept_timeout_union(cg, mod, rhs, "velo__acode"));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    "));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = ("));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    cx_push(cg, fn,
            cx_text(cg, "){ .velo__is_err = 0, .velo__ok = velo__apeer };\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* On a failed accept the bound local's `.velo__ok` is NULL; bail before
     * the straight-line ops that follow it dereference it -- the identical
     * posture emit_async_socket_park_into's own trailing bail takes. An OOM
     * inside the timeout literal's own velo_new_IoError call still faults
     * (velo_cgalloc's latch) the same way. */
    emit_fault_bail_if_latched(cg, fn, task);
}

/* The ordinary `<name> = accept(s, timeout=<duration>)` BINDING form: decode
 * the LET/ASSIGN target and hand it to emit_async_socket_accept_timeout_
 * park_into with dest == NULL -- the timed-accept twin of emit_async_socket_
 * park's wrapper above. */
void
emit_async_socket_accept_timeout_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                      const velo_ast_node_t *task,
                                      const velo_ast_node_t *st,
                                      const local_set_t *all, int *state)
{
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    if (!async_stmt_binding(st, &nm, &nl, &rhs) || rhs == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "unsupported timed-accept binding");
        return;
    }
    emit_async_socket_accept_timeout_park_into(cg, fn, mod, task, st, rhs,
                                               /*dest=*/NULL, nm, nl, all,
                                               state);
}

/* Emit one `connect(...)` park, in any of its shapes. The operands run once,
 * in source order, on first entry; velo_cg_connect_begin parks a pending Socket
 * in the task's pool (so a cancelled task's teardown abandons the connect, its
 * helper's result included) and velo__conn_armed keeps a re-entry from
 * starting a second one. Every entry then steps the connect: it says which fd
 * and which direction to wait on, which changes as a lookup turns into a
 * handshake, so the waiting direction is never baked in here. The deadline
 * bounds the whole call, and expiry is an IoError value like a refusal. */
void
emit_async_socket_connect_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const velo_ast_node_t *site, const velo_ast_node_t *rhs, const char *dest,
    const char *nm, uint32_t nl, const local_set_t *all, int *state)
{
    assert(rhs != NULL);
    const velo_ast_node_t *port = connect_port_arg(rhs);
    const velo_ast_node_t *kw = connect_timeout_kwarg(rhs);
    cg_resume_state(cg, state, rhs, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, rhs, -1);
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__conn_armed) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_cgstr *velo__caddr = "));
    cx_push(cg, fn, lower_native_expr(cg, mod, rhs->items.items[0]));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int64_t velo__cport = "));
    if (port != NULL) {
        cx_push(cg, fn, lower_native_expr(cg, mod, port));
    } else {
        cx_push(cg, fn, cx_text(cg, "0"));
    }
    cx_push(cg, fn, cx_text(cg, ";\n"));
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    emit_timeout_operand(cg, fn, mod, kw != NULL ? kw->a : NULL,
                         CG_CONNECT_DEFAULT_TIMEOUT, "");
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "velo__t->velo__conn_sock = velo_cg_connect_begin("
                     "velo__sockets, velo__caddr, %s, velo__cport, "
                     "velo__ctimeout, velo__cnone, velo__err);\n",
                     port != NULL ? "true" : "false"));
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo__t->velo__conn_deadline = "
                        "velo_cg_connect_deadline(velo__ctimeout, "
                        "velo__cnone);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__conn_armed = true;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_error_code_t velo__ccode;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo_cg_connect_step(velo__t->velo__conn_sock, "
                        "velo__t->velo__conn_deadline, &velo__ccode) == "
                        "VELO_CONNECT_WAIT) {\n"));
    cg->indent++;
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "const velo_connect_t *velo__cw = "
                        "velo__t->velo__conn_sock->connecting;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint32_t velo__cms = velo_cg_connect_park_ms("
                        "velo__t->velo__conn_sock, "
                        "velo__t->velo__conn_deadline);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__cms == 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    return VELO_TASK_IO_WAIT(velo__self, "
                        "velo_connect_wait_fd(velo__cw), "
                        "velo_connect_wait_events(velo__cw));\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "return VELO_TASK_IO_WAIT_TIMEOUT(velo__self, "
                        "velo_connect_wait_fd(velo__cw), "
                        "velo_connect_wait_events(velo__cw), velo__cms);\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__conn_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn,
            cx_text(cg, " = velo_cgconnect_eu(velo__sockets, velo__arena, "
                        "velo__t->velo__conn_sock, velo__ccode);\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* An OOM building the IoError latches; bail before a later op reads it. */
    emit_fault_bail_if_latched(cg, fn, task);
}

/* The ordinary `<name> = connect(...)` BINDING form. */
void
emit_async_socket_connect_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                               const velo_ast_node_t *task,
                               const velo_ast_node_t *st,
                               const local_set_t *all, int *state)
{
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    if (!async_stmt_binding(st, &nm, &nl, &rhs) || rhs == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED, "unsupported connect binding");
        return;
    }
    emit_async_socket_connect_park_into(cg, fn, mod, task, st, rhs,
                                        /*dest=*/NULL, nm, nl, all, state);
}

/* The `IoError{path: "", code: VELO_ERROR_SOCKET_READ_TIMEOUT}` error-union
 * LITERAL a timed sock_read lands when its deadline passes
 * before the fd ever becomes readable -- the C-backend twin of the VM's
 * `vm_sock_ioerror(..., VELO_ERROR_SOCKET_READ_TIMEOUT, ...)`, built the
 * same way lower_tls_union builds a TlsError literal just below: an empty
 * path (mirrors emit_sock_read_eu_wrapper's own genuine-failure literal --
 * an already-open socket has no "address attempted" to report) and the
 * reserved timeout code in place of VELO_ERROR_SOCKET_READ. */
static cx_node_t *
lower_sock_read_timeout_union(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *rhs)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    const velo_ast_node_t *ed = rhs->rtype->sdecl;
    cx_push(cg, seq,
            cx_textf(cg,
                     "){ .velo__is_err = 1, .velo__err = (velo_cgproto){%d, ",
                     struct_index(cg, ed)));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, ed->mod_id, ed, "velo_new_",
                         NULL, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, "(velo__arena, velo_cgstr_lit(velo__arena, \"\", 0), "
                        "(int64_t)VELO_ERROR_SOCKET_READ_TIMEOUT)} }"));
    return seq;
}

/* Emit one `<name> = sock_read(s, max[, timeout=<duration>])` park: the SAME
 * poll-then-park preamble as emit_async_socket_park just above, but four
 * things differ.
 * (1) `sock`/`max`[/`timeout`] are evaluated from source EXACTLY ONCE, on
 * the park's FIRST entry (`!velo__t->velo__read_armed`), and persisted into
 * `velo__t->velo__read_sock`/`velo__t->velo__read_max` for every later
 * re-entry to read back -- re-lowering an operand from source at each of
 * this function's several sites, on every not-yet-ready poll or deadline
 * re-check, would DIVERGE from the VM for an operand with a side effect (the
 * VM's bytecode operand is pushed once and the same stack value re-read on
 * resume) and grow unboundedly in cost for an expensive/allocating one.
 * `velo__read_armed` is cleared on every resolution (a poll failure,
 * a deadline expiry, or a completed read) so a LATER, unrelated sock_read in
 * the same task -- the loop case -- captures its own fresh operands rather
 * than reading a stale socket/max left by a prior call. `max` (and, when
 * given, `timeout`) is still checked for validity before the fd is ever
 * touched -- a bad argument must fault immediately, never block waiting on
 * a peer that has nothing to say about it (the C-backend twin of vm.c's
 * VELO_OP_SOCK_READ ordering) -- just captured once, inside the same arm,
 * rather than re-checked on every entry. (2) the bound local is an
 * error-union `str ! IoError`, not a plain value: a genuine read failure (a
 * closed/reset peer) is the EXPECTED half, constructed by the per-program
 * velo_cgsock_read_eu wrapper (codegen.c, emitted alongside the union's
 * typedef) — not a fault, unlike accept/sock_recv above. (3) WITH a
 * timeout, the not-ready branch also arms `velo__t->velo__read_deadline`
 * once (0 = not yet armed, computed from the persisted `timeout` at the same
 * first entry that arms `velo__read_armed`) and re-checks it by WALL CLOCK on
 * every re-entry — the same "store an absolute deadline, re-derive the
 * remaining budget on resume" idiom emit_domain_deadline_park/lower_native_
 * select already use for velo__deadline/velo__domain_deadline, not a read of
 * any "why did I wake" signal (there is none here either way: VELO_TASK_IO_
 * WAIT_TIMEOUT re-queues on fd-readiness OR the timer, and this re-entry does
 * not care which). Past the deadline it builds the SAME `IoError` shape a
 * peer/fd failure does (lower_sock_read_timeout_union), skipping the read
 * entirely — a slow client is an ordinary event a server handles, not a
 * fault. (4) A separate function rather than a branch inside emit_async_
 * socket_park, matching this file's existing precedent of one emitter per
 * distinct call shape (codegen.c's emit_open_eu_wrapper / emit_sock_eu_
 * wrappers / emit_conv_eu_wrapper are likewise three separate,
 * structurally-similar functions).
 *
 * @p dest / @p nm / @p nl split: the RAW C name @p dest when
 * hoisted as a `match` SUBJECT (park_dest), or the velo local
 * @p nm/@p nl for the ordinary `x = sock_read(...)` binding -- the same
 * split emit_async_socket_park_into and emit_async_tls_park_into carry. */
void
emit_async_socket_read_park_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                 const velo_ast_node_t *task,
                                 const velo_ast_node_t *site,
                                 const velo_ast_node_t *rhs, const char *dest,
                                 const char *nm, uint32_t nl,
                                 const local_set_t *all, int *state)
{
    assert(rhs != NULL);
    const velo_ast_node_t *sockarg = rhs->items.items[0];
    const velo_ast_node_t *maxarg = rhs->items.items[1];
    bool has_timeout = rhs->items.count == 3;
    const velo_ast_node_t *timeoutarg =
        has_timeout ? rhs->items.items[2]->a : NULL;
    cg_resume_state(cg, state, rhs, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, rhs, -1);
    emit_fault_bail_if_latched(cg, fn, task);
    /* Capture sock/max[/timeout] from source EXACTLY ONCE -- see the doc
     * comment above. Each operand is lowered into a LOCAL C temp here and every
     * later use (including the two reads a bounds check needs, e.g. `<= 0 || >
     * UINT32_MAX`) reads the temp, never the source AST again -- storing
     * straight into the task-struct field and re-lowering the source for each
     * bounds check would re-evaluate an operand with a side effect (pinned by
     * `native_sock_read_operands_evaluated_once`). A bad max/timeout is a
     * fault, checked here before the fd is ever touched (still the C-backend
     * twin of vm.c's VELO_OP_SOCK_READ ordering) and before velo__read_armed is
     * set, so a fault never leaves a half-captured operand set behind. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo__t->velo__read_armed) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int64_t velo__cmax = ("));
    cx_push(cg, fn, lower_native_expr(cg, mod, maxarg));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__cmax <= 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    /* The VM's wording names the actual builtin called (`sock_read` or
     * `sock_read_bytes`) -- read straight from the callee's own source
     * spelling rather than a hardcoded guess, so a
     * `sock_read_bytes(...)` call reports its own name, not its sibling's. */
    cx_push(cg, fn,
            cx_textf(cg,
                     "    velo_cgmsg(\"" VELO_LANG_FAULT_IO_MAX_FMT "\");\n",
                     (int)rhs->a->text_len, rhs->a->text));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    if (has_timeout) {
        emit_timeout_operand(cg, fn, mod, timeoutarg, NULL, "");
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, CG_BAD_TIMEOUT_TEST));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, bad_timeout_msg(cg, rhs, VELO_NAT_PARK_NONE, "    "));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_sock = "));
    cx_push(cg, fn, lower_native_expr(cg, mod, sockarg));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_max = velo__cmax;\n"));
    if (has_timeout) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_deadline =\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    " CG_TIMEOUT_DEADLINE ";\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_armed = true;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "int velo__pr = (velo__t->velo__read_sock != NULL "
                        "&& velo__t->velo__read_sock->fd >= 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "                    ? velo_ipc_poll_in(velo__t->"
                        "velo__read_sock->fd, 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "                    : -1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr < 0) {\n"));
    if (has_timeout) {
        /* The fault is task-fatal, so nothing reads the deadline again --
         * cleared anyway so the field's contract (cleared on success, fault,
         * or the timeout value) holds by inspection, the VM twin's rule. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo__t->velo__read_deadline = 0;\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__read_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                     velo_lang_fault_text(VELO_LANG_FAULT_SOCKET_POLL_FAILED)));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pr == 0) {\n"));
    cg->indent++;
    if (has_timeout) {
        /* The deadline is already armed by the capture block above (its one
         * arming site); re-check it by wall clock on every re-entry -- see
         * the function's own doc comment. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "uint64_t velo__rnow = velo_clock_now_ns();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_text(cg, "if (velo__rnow >= velo__t->velo__read_deadline) {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_deadline = 0;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_armed = false;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = "));
        cx_push(cg, fn, lower_sock_read_timeout_union(cg, mod, rhs));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "} else {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "uint32_t velo__rem = (uint32_t)((\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo__t->velo__read_deadline - velo__rnow "
                            "+ 999999ULL) / 1000000ULL);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__rem == 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo__rem = 1;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        /* `timeout=None` armed UINT64_MAX: park with no timer. */
        cx_push(cg, fn,
                cx_text(cg, "return velo__t->velo__read_deadline == "
                            "UINT64_MAX\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    ? VELO_TASK_IO_WAIT(velo__self, "
                            "velo__t->velo__read_sock->fd, VELO_IO_READ)\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    : VELO_TASK_IO_WAIT_TIMEOUT(velo__self, "
                            "velo__t->velo__read_sock->fd, VELO_IO_READ, "
                            "velo__rem);\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "return VELO_TASK_IO_WAIT(velo__self, velo__t->"
                            "velo__read_sock->fd, VELO_IO_READ);\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    /* Readable: run the read into the bound local — an error-union value,
     * not a plain str; a genuine read failure is IoError, not a fault. With
     * a timeout, the fd won the race, so clear the deadline for hygiene
     * (never stale for a LATER, unrelated timed sock_read in the same
     * task); the capture is cleared unconditionally so that later call
     * re-captures its own operands too. */
    if (has_timeout) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_deadline = 0;\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__read_armed = false;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn,
            cx_text(cg, " = velo_cgsock_read_eu(velo__arena, "
                        "velo__t->velo__read_sock, velo__t->"
                        "velo__read_max, velo__err);\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* An OOM inside the wrapper (or, on the expiry path, inside the timeout
     * literal's own velo_new_IoError call) still faults (velo_cgalloc's
     * latch); a genuine read failure does not -- it comes back as an
     * is_err=1 union value, which downstream `!`/match handles like any
     * other error union. */
    emit_fault_bail_if_latched(cg, fn, task);
}

/* The ordinary `<name> = sock_read(...)` BINDING form: decode the LET/ASSIGN
 * target and hand it to emit_async_socket_read_park_into with dest == NULL --
 * the sock_read twin of emit_async_socket_park's wrapper just above. */
void
emit_async_socket_read_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *task,
                            const velo_ast_node_t *st, const local_set_t *all,
                            int *state)
{
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    if (!async_stmt_binding(st, &nm, &nl, &rhs) || rhs == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED, "unsupported socket-read binding");
        return;
    }
    emit_async_socket_read_park_into(cg, fn, mod, task, st, rhs, /*dest=*/NULL,
                                     nm, nl, all, state);
}

/* The `int ! IoError` error-union LITERAL a sock_write
 * lands on either failure path -- the write twin of lower_sock_read_timeout_
 * union above, generalized to take the reserved code BY NAME: unlike a timed
 * sock_read (one fixed timeout code), a sock_write can land EITHER
 * velo_ipc_write_failure() (a genuine peer/fd failure mid-write) or VELO_
 * ERROR_SOCKET_WRITE_TIMEOUT (the deadline passed with bytes still unsent),
 * and both build the identical `IoError{path: "", code}` shape. */
static cx_node_t *
lower_sock_write_error_union(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                             const char *code_c_name)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    const velo_ast_node_t *ed = rhs->rtype->sdecl;
    cx_push(cg, seq,
            cx_textf(cg,
                     "){ .velo__is_err = 1, .velo__err = (velo_cgproto){%d, ",
                     struct_index(cg, ed)));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, ed->mod_id, ed, "velo_new_",
                         NULL, 0, NULL));
    cx_push(cg, seq,
            cx_textf(cg,
                     "(velo__arena, velo_cgstr_lit(velo__arena, \"\", 0), "
                     "(int64_t)%s)} }",
                     code_c_name));
    return seq;
}

/* The OK half of the same union -- a plain int64_t byte count, ALWAYS the
 * full length of `data` (matching sock_write()'s pre-existing all-or-
 * nothing contract: this is the only path that ever builds the OK half). */
static cx_node_t *
lower_sock_write_ok_union(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                          const char *ok_c_expr)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    cx_push(cg, seq,
            cx_textf(cg, "){ .velo__is_err = 0, .velo__ok = %s }", ok_c_expr));
    return seq;
}

/* The closed-Socket fault of a write, naming the call as written. */
static cx_node_t *
closed_write_msg(cg_t *cg, const velo_ast_node_t *call, const char *pad)
{
    int nl = 0;
    const char *nm = fault_op_name(call, VELO_NAT_PARK_NONE, &nl);
    return cx_textf(cg,
                    "%svelo_cgmsg(\"" VELO_LANG_FAULT_SOCK_CLOSED_FMT "\");\n",
                    pad, nl, nm);
}

/* A write's park: on the remaining budget, or with no timer at all when the
 * call was armed with `timeout=None` (the UINT64_MAX deadline). */
static cx_node_t *
write_park_return(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(
        cg, seq,
        cx_text(cg, "return velo__t->velo__write_deadline == UINT64_MAX\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    ? VELO_TASK_IO_WAIT(velo__self, velo__t->"
                        "velo__write_sock->fd, VELO_IO_WRITE)\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    : VELO_TASK_IO_WAIT_TIMEOUT(velo__self, velo__t->"
                        "velo__write_sock->fd, VELO_IO_WRITE, velo__wrem);\n"));
    return seq;
}

/* A framed write's (`sock_send`) fault: the kind's own text. */
static cx_node_t *
sock_send_fault_msg(cg_t *cg, velo_lang_fault_kind_t kind, const char *pad)
{
    return cx_textf(cg, "%svelo_cgmsg(\"%s\");\n", pad,
                    velo_lang_fault_text(kind));
}

/* `sock_send`'s oversized-message fault, checked on the captured operand
 * before the Socket is looked at (the VM's order). */
static void
emit_sock_send_too_long_check(cg_t *cg, cx_node_t *fn,
                              const velo_ast_node_t *task)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    if (velo__t->velo__write_data != NULL && "
                        "velo__t->velo__write_data->velo__len > "
                        "VELO_IPC_FRAME_MAX) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "        *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    /* The cap is baked into the literal at emit time. */
    cx_push(
        cg, fn,
        cx_textf(cg,
                 "        velo_cgmsg(\"" VELO_LANG_FAULT_SOCK_SEND_TOO_LONG_FMT
                 "\");\n",
                 VELO_IPC_FRAME_MAX));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    }\n"));
}

/* A finished write's result statement: the ok half of `int ! IoError` into
 * the park's destination, or nothing for the framed `sock_send` (None). */
static cx_node_t *
sock_write_ok_result(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                     const char *dest, const velo_ast_node_t *site,
                     const char *nm, uint32_t nl, bool framed)
{
    cx_node_t *seq = cx_seq(cg);
    if (framed) {
        cx_push(cg, seq, cx_text(cg, ";\n"));
        return seq;
    }
    cx_push(cg, seq, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, seq, cx_text(cg, " = "));
    cx_push(cg, seq, lower_sock_write_ok_union(cg, mod, rhs, "velo__wlen"));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    return seq;
}

/* Emit one `<name> = sock_write(s, data, timeout=<duration>)` park -- the write
 * twin of emit_async_socket_read_park_into above, and the shape it borrows is
 * the same poll-then-park preamble, but write has ONE structural difference
 * read does not: a write must send EVERY byte of `data` before it may report
 * success (sock_write()'s pre-existing all-or- nothing contract, kept), while
 * sock_read is a single partial-return attempt with nothing to resume. So this
 * emits a state machine with TWO park-return sites instead of one -- not yet
 * writable, and writable-but- partial -- both bounded by the SAME deadline, and
 * `velo__t->velo__write_ off` (not present on the read side at all) tracks how
 * much of `data` already went out across however many re-entries it takes.
 *
 * `sockarg`/`dataarg`/`timeoutarg` are evaluated from source EXACTLY ONCE --
 * re-lowering them at each of this function's several sites on every
 * not-yet-writable/partial-write re-entry would diverge from the VM for an
 * operand with a side effect and grow unboundedly in cost for an expensive one,
 * so the gate needs no restriction on the operand's cost. The capture reuses
 * the EXISTING "is the deadline armed yet" test (`velo__t->velo__write_deadline
 * == 0`) as its own "have the operands been captured yet" signal, since a timed
 * sock_write is never un-timed -- every entry that needs to arm the deadline is
 * exactly the entry that needs to capture `sock`/`data` too, so one test serves
 * both and `sockarg`/`dataarg` are persisted into
 * `velo__t->velo__write_sock`/`velo__t->velo__write_data` right where the
 * deadline itself is computed. The bad-timeout fault check sits inside that
 * same arm, so it also happens exactly once.
 *
 * The deadline is armed UNCONDITIONALLY on every entry (if not already
 * armed), rather than only inside a "not yet ready" branch the way sock_
 * read's own arm does -- deliberately, because write has two places that may
 * need to park (not writable, or writable-but-partial) and arming in only
 * one of them would leave the OTHER needing its own "if (deadline == 0)
 * arm" copy; hoisting it here keeps the check in exactly one place. The
 * "has the deadline passed" test likewise runs ONCE per entry, and its
 * result (`velo__wnow`/the computed `velo__wrem`) is reused by BOTH park-
 * return sites below it, rather than re-reading the clock and recomputing
 * the remaining budget twice per entry.
 *
 * A bad timeout is a fault, checked before the fd is ever touched -- the
 * same ordering sock_read's own bad-argument check uses. There is no
 * equivalent of sock_read's bad-`max` check: an empty `data` is not an
 * error, it is reported as an immediate success (0 bytes needed, 0 bytes
 * sent) without ever touching the fd, via the `velo__write_off >=
 * velo__wlen` arm below (true immediately when `velo__wlen` is 0). */
static void
emit_async_socket_write_park_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                  const velo_ast_node_t *task,
                                  const velo_ast_node_t *site,
                                  const velo_ast_node_t *rhs, const char *dest,
                                  const char *nm, uint32_t nl,
                                  const local_set_t *all, int *state)
{
    assert(rhs != NULL);
    assert(rhs->items.count == 2 || rhs->items.count == 3);
    const velo_ast_node_t *sockarg = rhs->items.items[0];
    const velo_ast_node_t *dataarg = rhs->items.items[1];
    const velo_ast_node_t *timeoutarg =
        rhs->items.count == 3 ? rhs->items.items[2]->a : NULL;
    bool framed = node_is_sock_send_call(rhs);
    cg_resume_state(cg, state, rhs, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    cg_cancel_note(cg, *state, rhs, -1);
    emit_fault_bail_if_latched(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__t->velo__write_deadline == 0) {\n"));
    /* The operands in source order, then the timeout check, then the
     * closed-Socket check: the VM's SOCK_WRITE order. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__write_sock = "));
    cx_push(cg, fn, lower_native_expr(cg, mod, sockarg));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__write_data = "));
    cx_push(cg, fn, lower_native_expr(cg, mod, dataarg));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    emit_timeout_operand(cg, fn, mod, timeoutarg, CG_WRITE_DEFAULT_TIMEOUT,
                         "    ");
    /* An operand that faulted keeps its own fault and site. */
    cg->indent++;
    emit_fault_bail_if_latched(cg, fn, task);
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    " CG_BAD_TIMEOUT_TEST));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "        *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, bad_timeout_msg(cg, rhs, VELO_NAT_PARK_NONE, "        "));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    }\n"));
    if (framed) {
        emit_sock_send_too_long_check(cg, fn, task);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    if (velo__t->velo__write_sock == NULL || "
                        "velo__t->velo__write_sock->fd < 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "        *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            framed ? sock_send_fault_msg(cg, VELO_LANG_FAULT_SOCK_SEND_FAILED,
                                         "        ")
                   : closed_write_msg(cg, rhs, "        "));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    }\n"));
    if (framed) {
        /* The one frame the resumable send below writes. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg,
                        "    velo__t->velo__write_data = velo_cg_sock_frame("
                        "velo__arena, velo__t->velo__write_data);\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__write_deadline =\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "        " CG_TIMEOUT_DEADLINE ";\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "int64_t velo__wlen = (velo__t->velo__write_data) "
                        "!= NULL ? (velo__t->velo__write_data)->velo__len "
                        ": 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__t->velo__write_off >= velo__wlen) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_off = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            sock_write_ok_result(cg, mod, rhs, dest, site, nm, nl, framed));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    /* Poll first, the deadline only when nothing fits: the VM's order, so a
     * poll (`timeout=0`) still sends what fits. A listener never polls
     * writable: its write is tried at once and fails. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "int velo__pw = (velo__t->velo__write_sock != NULL "
                        "&& velo__t->velo__write_sock->fd >= 0)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "                    ? (velo__t->velo__write_sock->"
                        "is_listener ? 1 : velo_ipc_poll_out(velo__t->"
                        "velo__write_sock->fd, 0))\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "                    : -1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "uint64_t velo__wnow = velo_clock_now_ns();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__pw == 0 && velo__wnow >= "
                        "velo__t->velo__write_deadline) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_off = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    if (framed) {
        cx_push(cg, fn, cx_text(cg, "*velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                sock_send_fault_msg(cg, VELO_LANG_FAULT_SOCK_SEND_TIMEOUT, ""));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
    } else {
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = "));
        cx_push(cg, fn,
                lower_sock_write_error_union(
                    cg, mod, rhs, "VELO_ERROR_SOCKET_WRITE_TIMEOUT"));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    /* A past deadline (a poll, or a zero-progress chunk after expiry) parks
     * 1 ms and times out on the next not-ready poll, as the VM does. */
    cx_push(cg, fn,
            cx_text(cg, "uint32_t velo__wrem = velo__t->velo__write_deadline "
                        "> velo__wnow\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    ? (uint32_t)((velo__t->velo__write_deadline - "
                        "velo__wnow + 999999ULL) / 1000000ULL)\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    : 1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__wrem == 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__wrem = 1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__pw < 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__write_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    velo__t->velo__write_off = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                     velo_lang_fault_text(VELO_LANG_FAULT_SOCKET_POLL_FAILED)));
    cx_push(cg, fn, cx_indent(cg));
    emit_fault_bail_goto(cg, fn, task);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else if (velo__pw == 0) {\n"));
    cg->indent++;
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, write_park_return(cg));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    /* Writable: send one chunk starting at the offset already sent on a
     * prior re-entry (0 the first time). */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "uint32_t velo__wn = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "int velo__wrc = velo_ipc_write_nowait(velo__t->"
                        "velo__write_sock->fd, (velo__t->velo__write_data)"
                        "->velo__bytes + velo__t->velo__write_off,\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "    (uint32_t)(velo__wlen - velo__t->velo__write_off"
                        "), &velo__wn);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__wrc < 0) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo_error_code_t velo__wfail = "
                        "velo_ipc_write_failure();\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_off = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    if (framed) {
        cx_push(cg, fn, cx_text(cg, "(void)velo__wfail;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "*velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                sock_send_fault_msg(cg, VELO_LANG_FAULT_SOCK_SEND_FAILED, ""));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
    } else {
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = "));
        cx_push(cg, fn,
                lower_sock_write_error_union(cg, mod, rhs, "velo__wfail"));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo__t->velo__write_off += (int64_t)velo__wn;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "if (velo__t->velo__write_off >= velo__wlen) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_deadline = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__t->velo__write_off = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            sock_write_ok_result(cg, mod, rhs, dest, site, nm, nl, framed));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    /* Partial write: run this park again at once while a chunk made progress.
     * Its poll sends more while the descriptor stays writable and parks (or,
     * past the deadline, times out) only once it is not: the VM's
     * SOCK_WRITE, so a poll (`timeout=0`) never waits. A chunk that sent
     * nothing (the poll said writable, the write found it full) parks, so a
     * disagreeing poll cannot spin the thread. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__wn > 0) {\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "    goto velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, write_park_return(cg));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* Closes the OUTERMOST `{` opened right after the label/fault-bail (six
     * closes total for this function: E/D/C/B/A's own `else` branches, plus
     * this one for the wrapping block itself -- sock_read's matching
     * emitter needs only two, one level of if/else inside one wrap, because
     * it never has write's D/E park-on-partial-write levels; the first-entry
     * capture arm, is a sibling `if` at the SAME level as `int64_t
     * velo__wlen` just below it, not a nesting level of its own). */
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* An OOM inside either union literal's own velo_new_IoError call still
     * faults (velo_cgalloc's latch); a genuine write failure or a timeout
     * does not -- each comes back as an is_err=1 union value, which
     * downstream `!`/match handles like any other error union. */
    emit_fault_bail_if_latched(cg, fn, task);
}

/* Every socket park (node_is_socket_park) into @p dest, or into the binding
 * @p nm when @p dest is NULL: the one place that picks the emitter for each
 * shape, read by the binding, `!` and `match`-subject sites alike. */
void
emit_async_socket_park_any_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                const velo_ast_node_t *task,
                                const velo_ast_node_t *site,
                                const velo_ast_node_t *rhs, const char *dest,
                                const char *nm, uint32_t nl,
                                const local_set_t *all, int *state)
{
    if (node_is_connect_call(rhs)) {
        emit_async_socket_connect_park_into(cg, fn, mod, task, site, rhs, dest,
                                            nm, nl, all, state);
    } else if (node_is_sock_read_call(rhs)) {
        emit_async_socket_read_park_into(cg, fn, mod, task, site, rhs, dest, nm,
                                         nl, all, state);
    } else if (node_is_sock_write_call(rhs)) {
        emit_async_socket_write_park_into(cg, fn, mod, task, site, rhs, dest,
                                          nm, nl, all, state);
    } else if (node_is_accept_call(rhs)) {
        emit_async_socket_accept_timeout_park_into(cg, fn, mod, task, site, rhs,
                                                   dest, nm, nl, all, state);
    } else {
        emit_async_socket_park_into(cg, fn, mod, task, site, rhs, dest, nm, nl,
                                    all, state);
    }
}

/* The `<name> = <socket park>` BINDING form: decode the LET/ASSIGN target and
 * hand it to emit_async_socket_park_any_into with dest == NULL; a bare
 * `sock_send` statement goes there with no target at all. */
void
emit_async_socket_park_any(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state)
{
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    if (st->kind == VELO_AST_EXPR_STMT && node_is_sock_send_call(st->a)) {
        /* A bare `sock_send`: None, nothing to bind. */
        emit_async_socket_park_any_into(cg, fn, mod, task, st, st->a,
                                        /*dest=*/NULL, NULL, 0, all, state);
        return;
    }
    if (!async_stmt_binding(st, &nm, &nl, &rhs) || rhs == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED, "unsupported socket-park binding");
        return;
    }
    emit_async_socket_park_any_into(cg, fn, mod, task, st, rhs, /*dest=*/NULL,
                                    nm, nl, all, state);
}

/* The error-union LITERAL a `tls` operation lands: the OK half when @p ok is
 * non-NULL, the `TlsError` half when it is NULL. ONE spelling for every one of
 * the (five kinds x two halves) sites emit_async_tls_park has, because the
 * alternative is ten places that must agree on the union's typedef name, the
 * cgproto tag and the constructor's argument order.
 *
 * `velo_new_TlsError(arena, msg, detail)` is the mirror of the VM's
 * vm_tls_error, and the two build the SAME two fields in the SAME order from
 * the SAME sources: velo_tlslang_op_name through velo_cg_tls_op, and
 * velo_tls_error_string through velo_cg_tls_detail. The checker holds the error
 * struct to exactly two `str` fields (check_native_park_signature) so that this
 * two-argument call and the VM's two-field struct cannot both be wrong about a
 * declaration that grew a third. */
static cx_node_t *
lower_tls_union(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                velo_nat_park_t kind, const char *ok)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    if (ok != NULL) {
        cx_push(cg, seq,
                cx_textf(cg, "){ .velo__is_err = 0, .velo__ok = %s }", ok));
        return seq;
    }
    const velo_ast_node_t *ed = rhs->rtype->sdecl;
    cx_push(cg, seq,
            cx_textf(cg,
                     "){ .velo__is_err = 1, .velo__err = (velo_cgproto){%d, ",
                     struct_index(cg, ed)));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, ed->mod_id, ed, "velo_new_",
                         NULL, 0, NULL));
    cx_push(cg, seq,
            cx_textf(cg,
                     "(velo__arena, velo_cg_tls_op(velo__arena, %d), "
                     "velo_cg_tls_detail(velo__arena))} }",
                     (int)kind));
    return seq;
}

/* The ERROR half of a TIMED `read_tls`/`write_tls`'s union, for its deadline
 * expiry -- the TLS twin of lower_sock_read_timeout_union,
 * and a SEPARATE function from lower_tls_union just above for the identical
 * reason that one's own doc comment gives for keeping this file's per-shape
 * emitters apart: `detail` here is `velo_cg_tls_timeout_detail` (a fixed
 * string), never `velo_cg_tls_detail` (the backend's last genuine failure,
 * which a deadline expiry never produced). */
static cx_node_t *
lower_tls_timeout_union(cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs,
                        velo_nat_park_t kind)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, rhs->rtype,
                         CT_ERRUNION, NULL));
    const velo_ast_node_t *ed = rhs->rtype->sdecl;
    cx_push(cg, seq,
            cx_textf(cg,
                     "){ .velo__is_err = 1, .velo__err = (velo_cgproto){%d, ",
                     struct_index(cg, ed)));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, ed->mod_id, ed, "velo_new_",
                         NULL, 0, NULL));
    cx_push(cg, seq,
            cx_textf(cg,
                     "(velo__arena, velo_cg_tls_op(velo__arena, %d), "
                     "velo_cg_tls_timeout_detail(velo__arena))} }",
                     (int)kind));
    return seq;
}

/* Emit one `<tls op>(...)` park into @p dest / @p nm: the
 * TLS twin of emit_async_socket_read_park, and the differences from it are the
 * whole of what that slice added.
 *
 * TWO CALLERS, ONE BODY. The binding form `x = <op>(...)` comes
 * through emit_async_tls_park below; a `match <op>(...):` SUBJECT comes
 * straight here with @p dest naming the match's own temp. Routing the second
 * through this emitter rather than giving it a copy is the whole point: the
 * park's step, its direction rule, its persist-and-return, its error-union
 * literal and its fault bail are written ONCE, so the two spellings of the
 * same program cannot lower differently.
 *
 * @p site is the node a failure is reported against (the statement, or the
 * match); @p rhs is the call itself.
 *
 *  1. THERE IS NO POLL. A socket park asks `velo_ipc_poll_in` whether the fd is
 *     readable and parks on READABILITY. A TLS operation cannot: the step
 * itself is the only thing that knows whether the record layer is waiting to
 * READ or to WRITE, and a read that answers WANT_WRITE parked on readability
 *     deadlocks against a peer that is itself waiting to read (velo/tls.h's
 * file comment). So the shape is step-then-park-on-the-answer, and the answer
 * is read through the ONE direction rule both backends share (velo_cg_tls_wait
 * -> velo_tlslang_step_events).
 *  2. THE OPERANDS CARRY NO STATE ACROSS THE PARK. A resume re-enters at this
 *     label and re-steps with the same session, which is exactly the shim's
 *     "call the SAME function again with the SAME arguments" contract -- so
 *     nothing about a TLS operation is held in a hidden per-task slot, and a
 *     task cancelled mid-park orphans no session (its program still holds the
 *     `TlsConn` value and closes it).
 *  3. TWO OF THE FIVE KINDS NEVER WAIT (accept/connect). They are lowered here
 *     anyway, because what they need is the other half of this emitter -- a
 *     velo `Socket` turned into a descriptor inside C and an error-union VALUE
 *     built from the shim's message -- and a second arm for them would be a
 *     second place for the two backends to disagree about a `tls` call
 *     (velo_nat_park_t carries the argument).
 *
 * The bound local is the `! TlsError` union, never a plain value: every failure
 * a peer can cause is the EXPECTED half. The ONE fault left is a non-positive
 * `max`, checked before the session is touched -- sock_read's ordering and its
 * reason. */
void
emit_async_tls_park_into(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task,
                         const velo_ast_node_t *site,
                         const velo_ast_node_t *rhs, const char *dest,
                         const char *nm, uint32_t nl, const local_set_t *all,
                         int *state)
{
    velo_nat_park_t kind = tls_park_kind_of(cg, mod, rhs);
    if (kind == VELO_NAT_PARK_NONE) {
        cg_fail(cg, site, VELO_CG_UNSUPPORTED, "unsupported tls-park binding");
        return;
    }
    bool begins =
        kind == VELO_NAT_PARK_TLS_ACCEPT || kind == VELO_NAT_PARK_TLS_CONNECT;
    /* TIMED read_tls/write_tls or handshake_tls ):
     * a trailing `timeout=<duration>` KWARG, admitted only for the
     * three waiting kinds (typecheck_call.c's check_tls_timed_call is the only
     * place that can produce one here -- accept_tls/connect_tls never carry
     * one). */
    bool has_timeout = tls_call_has_deadline(rhs, kind);
    /* NULL for an untimed write: it runs under the default. */
    const velo_ast_node_t *timeout_kw =
        tls_call_is_timed(rhs, kind)
            ? rhs->items.items[tls_wait_base_arity(kind)]
            : NULL;
    const velo_ast_node_t *a0 = rhs->items.items[0];
    cg_resume_state(cg, state, rhs, -1); /* the plan's number */
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    if (begins) {
        /* accept_tls / connect_tls take this label but never store it in
         * `user_state` (they never wait), and the plan lists no park. */
        cg_cancel_note_none(cg, *state);
    } else {
        cg_cancel_note(cg, *state, rhs, -1);
    }
    emit_fault_bail_if_latched(cg, fn, task);
    if (begins) {
        /* accept_tls/connect_tls never park (no VELO_TASK_IO_WAIT below), so
         * this label is never re-entered for them -- every operand here is
         * already evaluated exactly once with no capture needed (as for
         * connect/listen/ sock_send on the plain-socket side). */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_tls_conn_t *velo__tc = "));
        cx_push(cg, fn,
                cx_text(cg, kind == VELO_NAT_PARK_TLS_ACCEPT
                                ? "velo_tlslang_accept_begin("
                                : "velo_tlslang_connect_begin("));
        cx_push(cg, fn, lower_native_expr(cg, mod, a0));
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, lower_native_expr(cg, mod, rhs->items.items[1]));
        if (kind == VELO_NAT_PARK_TLS_CONNECT) {
            /* The hostname's bytes: a `velo_cgstr` is not NUL-terminated, so
             * the seam takes a pointer and a length (tlslang.h), which is also
             * what lets one C entry point serve both backends. */
            cx_push(cg, fn, cx_text(cg, ", ("));
            cx_push(cg, fn, lower_native_expr(cg, mod, rhs->items.items[2]));
            cx_push(cg, fn, cx_text(cg, ")->velo__bytes, (size_t)("));
            cx_push(cg, fn, lower_native_expr(cg, mod, rhs->items.items[2]));
            cx_push(cg, fn, cx_text(cg, ")->velo__len"));
        }
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__tc != NULL) {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = "));
        cx_push(cg, fn, lower_tls_union(cg, mod, rhs, kind, "velo__tc"));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "} else {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = "));
        cx_push(cg, fn, lower_tls_union(cg, mod, rhs, kind, NULL));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        emit_fault_bail_if_latched(cg, fn, task);
        return;
    }
    /* A WAITING kind (read_tls/write_tls/handshake_tls): capture the session
     * (and, for read/write, the max/data operand) from source EXACTLY ONCE, on
     * the park's first entry, into per-task struct fields read back on every
     * later re-entry instead of re-lowering the source AST -- the TLS twin of
     * the sock_read/sock_write/accept capture. Re-evaluating `a0`/`items[1]`
     * from source at each of this function's several sites on every not-yet-
     * ready re-entry (the step, the direction wait, and -- for read_tls -- the
     * bad-max fault check) would DIVERGE from the VM for an operand with a side
     * effect (`write_tls(conn, render(), ...)` would run `render()` again on
     * every WANT_WRITE/WANT_READ re-entry while the VM evaluates its bytecode
     * operand once and re-reads the same stack slot on resume) and grow
     * unboundedly in cost/memory for an expensive one.
     *
     * Three independent field triplets (`velo__tlsr_*`/`velo__tlsw_*`/
     * `velo__tlsh_*`), one per kind, because a task may hold more than one of
     * read_tls/write_tls/handshake_tls and each must arm and clear on its own
     * -- the same reasoning velo__read_sock/velo__write_sock/velo__acc_sock
     * stay separate from each other. `<kind>_armed` is cleared the moment the
     * op resolves (`VELO_TLS_DONE` or a `TlsError`) so a LATER, unrelated
     * call of the same kind in the same task -- a read/write loop -- captures
     * its own fresh operands rather than reading a stale session/max/data
     * left by a prior call. A bad `max` (read_tls only) is still a FAULT,
     * checked before the session is ever stepped -- sock_read's ordering and
     * its reason -- but only on the capturing entry, inside the same
     * arm, rather than re-checked on every re-entry. */
    const char *conn_field =
        kind == VELO_NAT_PARK_TLS_READ    ? "velo__t->velo__tlsr_conn"
        : kind == VELO_NAT_PARK_TLS_WRITE ? "velo__t->velo__tlsw_conn"
                                          : "velo__t->velo__tlsh_conn";
    const char *armed_field =
        kind == VELO_NAT_PARK_TLS_READ    ? "velo__t->velo__tlsr_armed"
        : kind == VELO_NAT_PARK_TLS_WRITE ? "velo__t->velo__tlsw_armed"
                                          : "velo__t->velo__tlsh_armed";
    /* Only meaningful (and only ever read/armed) when has_timeout; computed
     * for both kinds regardless since it is just a string. */
    const char *deadline_field =
        kind == VELO_NAT_PARK_TLS_READ    ? "velo__t->velo__tlsr_deadline"
        : kind == VELO_NAT_PARK_TLS_WRITE ? "velo__t->velo__tlsw_deadline"
                                          : "velo__t->velo__tlsh_deadline";
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (!%s) {\n", armed_field));
    cg->indent++;
    if (kind == VELO_NAT_PARK_TLS_READ) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "int64_t velo__cmax = ("));
        cx_push(cg, fn, lower_native_expr(cg, mod, rhs->items.items[1]));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__cmax <= 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        /* The operation called (`read_tls` or `read_tls_bytes`), derived from
         * the call's types exactly as the VM does (fault_op_name),
         * so an aliased or dotted binding is named the same. */
        int onl = 0;
        const char *onm = fault_op_name(rhs, kind, &onl);
        cx_push(cg, fn,
                cx_textf(
                    cg, "    velo_cgmsg(\"" VELO_LANG_FAULT_IO_MAX_FMT "\");\n",
                    onl, onm));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = ", conn_field));
        cx_push(cg, fn, lower_native_expr(cg, mod, a0));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__tlsr_max = velo__cmax;\n"));
    } else if (kind == VELO_NAT_PARK_TLS_WRITE) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = ", conn_field));
        cx_push(cg, fn, lower_native_expr(cg, mod, a0));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->velo__tlsw_data = "));
        cx_push(cg, fn, lower_native_expr(cg, mod, rhs->items.items[1]));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    } else {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = ", conn_field));
        cx_push(cg, fn, lower_native_expr(cg, mod, a0));
        cx_push(cg, fn, cx_text(cg, ";\n"));
    }
    if (has_timeout) {
        /* `timeout` is captured and validated HERE -- inside the SAME
         * "first entry" arm as the session/max/data above, exactly once --
         * the identical reasoning sock_read's/sock_write's own timeout
         * capture gives: a bad timeout is a FAULT,
         * checked before the session is ever stepped. */
        emit_timeout_operand(cg, fn, mod,
                             timeout_kw != NULL ? timeout_kw->a : NULL,
                             CG_WRITE_DEFAULT_TIMEOUT, "");
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, CG_BAD_TIMEOUT_TEST));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    *velo__err = VELO_ERROR_LANG_RUNTIME;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, bad_timeout_msg(cg, rhs, kind, "    "));
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s =\n", deadline_field));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    " CG_TIMEOUT_DEADLINE ";\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "%s = true;\n", armed_field));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    if (kind == VELO_NAT_PARK_TLS_READ) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_cgstr *velo__tstr = NULL;\n"));
    } else if (kind == VELO_NAT_PARK_TLS_WRITE) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "int64_t velo__tn = 0;\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int velo__tstep = "));
    if (kind == VELO_NAT_PARK_TLS_HANDSHAKE) {
        cx_push(
            cg, fn,
            cx_textf(cg, "(int)velo_tls_handshake_step(%s);\n", conn_field));
    } else if (kind == VELO_NAT_PARK_TLS_READ) {
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo_cg_tls_read_attempt(velo__arena, %s, "
                         "velo__t->velo__tlsr_max, &velo__tstr);\n",
                         conn_field));
    } else {
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo_cg_tls_write_attempt(%s, "
                         "velo__t->velo__tlsw_data, &velo__tn);\n",
                         conn_field));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int velo__tfd = -1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "int velo__tev = velo_cg_tls_wait(%s, velo__tstep, "
                     "&velo__tfd);\n",
                     conn_field));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__tev != 0) {\n"));
    cg->indent++;
    if (has_timeout) {
        /* The deadline is already armed by the capture block above (its one
         * arming site); re-check it by wall clock on every re-entry -- the
         * same idiom emit_async_socket_read_park_into's own doc comment
         * gives for velo__read_deadline. Expiry builds the SAME `TlsError`
         * shape a genuine failure does (lower_tls_timeout_union), skipping
         * the re-park entirely -- a slow/stalled peer is an ordinary event a
         * server handles, not a fault. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "uint64_t velo__rnow = velo_clock_now_ns();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "if (velo__rnow >= %s) {\n", deadline_field));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = 0;\n", deadline_field));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = false;\n", armed_field));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_tls_mark_timeout();\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
        cx_push(cg, fn, cx_text(cg, " = "));
        cx_push(cg, fn, lower_tls_timeout_union(cg, mod, rhs, kind));
        cx_push(cg, fn, cx_text(cg, ";\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "} else {\n"));
        cg->indent++;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "uint32_t velo__rem = (uint32_t)((\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "    %s - velo__rnow + 999999ULL) / 1000000ULL);\n",
                         deadline_field));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo__rem == 0) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    velo__rem = 1;\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        /* `timeout=None` armed UINT64_MAX: park with no timer. */
        cx_push(cg, fn,
                cx_textf(cg, "return %s == UINT64_MAX\n", deadline_field));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    ? VELO_TASK_IO_WAIT(velo__self, "
                            "velo__tfd, velo__tev)\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    : VELO_TASK_IO_WAIT_TIMEOUT(velo__self, "
                            "velo__tfd, velo__tev, velo__rem);\n"));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    } else {
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "return VELO_TASK_IO_WAIT(velo__self, velo__tfd, "
                            "velo__tev);\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    /* Resolved -- DONE or a TlsError, neither of which waits again -- so the
     * capture is cleared unconditionally, the same "clear on every
     * resolution, success or failure" posture velo__read_armed/velo__acc_
     * armed already have. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "%s = false;\n", armed_field));
    if (has_timeout) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "%s = 0;\n", deadline_field));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo__tstep == (int)VELO_TLS_DONE) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = "));
    cx_push(cg, fn,
            lower_tls_union(cg, mod, rhs, kind,
                            kind == VELO_NAT_PARK_TLS_HANDSHAKE ? "1"
                            : kind == VELO_NAT_PARK_TLS_READ    ? "velo__tstr"
                                                                : "velo__tn"));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, site, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = "));
    cx_push(cg, fn, lower_tls_union(cg, mod, rhs, kind, NULL));
    cx_push(cg, fn, cx_text(cg, ";\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    /* An OOM inside the read's buffer allocation still faults (velo_cgalloc's
     * latch); a TLS failure does not -- it comes back as an is_err=1 union the
     * downstream `match` handles like any other. */
    emit_fault_bail_if_latched(cg, fn, task);
}

/* The BINDING form -- `<name> = <tls op>(...)` as a statement. Decodes the
 * target name off the LET/ASSIGN and hands the rest to the one emitter above;
 * the hoisted `match` SUBJECT calls that emitter directly with a
 * raw destination instead. */
void
emit_async_tls_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    const velo_ast_node_t *task, const velo_ast_node_t *st,
                    const local_set_t *all, int *state)
{
    const char *nm;
    uint32_t nl;
    const velo_ast_node_t *rhs;
    if (!async_stmt_binding(st, &nm, &nl, &rhs) || rhs == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED, "unsupported tls-park binding");
        return;
    }
    emit_async_tls_park_into(cg, fn, mod, task, st, rhs, /*dest=*/NULL, nm, nl,
                             all, state);
}
