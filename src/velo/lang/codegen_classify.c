/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Node and task classification for the C backend: the socket / tls /
 * channel park and op predicates, async-ness (task_is_async,
 * task_is_async_eff over the spawn graph, node_has_async), the
 * sync-call-to-async admission (call_to_async_ok_ex and its alias / fence /
 * @extern-signature rules), async call roots and Domain shape, await
 * decoding and slot counts, and the temp names a loop or an inline spawn
 * mints. Split out of codegen.c; see that file's header for the
 * family. This file keeps the park and op predicates and async-ness;
 * codegen_classify_call.c holds the sync-call-to-async admission and
 * codegen_classify_await.c the async call roots, await decoding and temp
 * names (what they call across: codegen_classify_internal.h). */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h> /* SIZE_MAX (extern_native_struct_c_size's sentinel) */
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/chan.h" /* velo_lang_chan_type_is_request */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h" /* chan_park_operand_ok */
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/extern_ffi.h"     /* fixed-width field classification */
#include "velo/lang/extern_plan.h"    /* the recorded @extern plan */
#include "velo/lang/file_park_plan.h" /* the file latch's sites */
#include "velo/lang/meta.h"
#include "velo/lang/native.h" /* velo_lang_native_at (@native rows) */
#include "velo/lang/nopark_plan.h"
#include "velo/types.h"

/* True if @p node's subtree contains a `sleep` (a suspend point) anywhere. */
static velo_ast_visit_t
node_has_sleep_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_SLEEP) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_sleep(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_sleep_visit, NULL);
}

/* True if @p task suspends — i.e. its body contains a `sleep`. Such a task is
 * lowered to a Velo state-machine task rather than a plain function. */
static bool
task_suspends(const velo_ast_node_t *task)
{
    return task->b != NULL && node_has_sleep(task->b);
}

/* True if @p n is a call to the socket op named @p name — a self-contained name
 * check (used by the early async detectors, before the shared call helpers).
 *
 * UNLIKE a `tls` op (an ordinary DECLARED task, resolved through
 * tls_park_kind_of_resolved off the checker's resolved_decl, so
 * `call_is_user_task` would wrongly exclude a genuine call there), every name
 * this function is ever called with (accept/sock_recv/sock_send/sock_read/
 * sock_write/listen/connect/sock_port) is a true compiler SPECIAL FORM,
 * resolved in typecheck.c's `check_call_special_forms` by the identical
 * `!shadowed && name_eq(...)` shape `Chan`/`send`/`recv`/`close` use — so the
 * two guards `chan_call_named` and `call_is_unshadowed` carry belong here too:
 * a DECLARED task of one of these names lowers correctly regardless (the
 * real dispatch resolves a task call through `callee_task_decl` ahead of any
 * bare-name park check), but a LOCAL function value of the same name
 * (`accept: (int) -> int = lambda v: v + 9; accept(2)`) must not be
 * mis-selected by `node_is_socket_park` as the park lowering. */
bool
socket_call_named(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT && n->a->text_len == len &&
           memcmp(n->a->text, name, len) == 0 && !call_is_user_decl(n) &&
           ctype_of(n->a) != CT_FUNC;
}

/* The socket ops that park the task on the fd: accept(s) / sock_recv(c) /
 * sock_read(c, max) / sock_write(c, data) and sock_send(c, msg) (every write
 * parks on writability, timed or not) / connect. */
bool
node_is_socket_park(const velo_ast_node_t *n)
{
    return socket_call_named(n, "accept", 6) ||
           socket_call_named(n, "sock_recv", 9) || node_is_sock_read_call(n) ||
           node_is_sock_write_call(n) || node_is_connect_call(n);
}

/* `connect` in any shape, TCP or AF_UNIX, timed or not: one park and one
 * emitter. Read by node_is_socket_park and at every site that picks the
 * emitter (emit_top_socket_park_bind, emit_async_stmt's socket arm, the `!`
 * hoist and the `match` subject hoist), and by the struct-member walker. */
bool
node_is_connect_call(const velo_ast_node_t *n)
{
    return socket_call_named(n, "connect", 7);
}

/* The port operand of `connect(host, port[, timeout=...])`, NULL for the
 * AF_UNIX form. Items past the address are told apart by kind, since
 * `connect(path, timeout=t)` has as many as `connect(host, port)`. */
const velo_ast_node_t *
connect_port_arg(const velo_ast_node_t *n)
{
    return n->items.count >= 2 && n->items.items[1]->kind != VELO_AST_KWARG
               ? n->items.items[1]
               : NULL;
}

/* The `timeout=` KWARG of a connect, NULL when it has none. */
const velo_ast_node_t *
connect_timeout_kwarg(const velo_ast_node_t *n)
{
    const velo_ast_node_t *last = n->items.items[n->items.count - 1];
    return last->kind == VELO_AST_KWARG ? last : NULL;
}

/* A raw-stream READ call in EITHER spelling: `sock_read` or its byte-typed
 * twin `sock_read_bytes`. ONE predicate because the
 * two are the same lowering end to end -- the same park, the same
 * velo_cgsock_read_eu wrapper, the same struct members, the same
 * evaluate-once capture -- and only the RECORDED result type
 * differs, which every emitter reads through `rtype`/ctype_of (a `bytes` is
 * CT_STRING). Every site reads this rather than the bare name:
 * node_is_socket_park above, socket_park_bind_ok (codegen_gate_park.c), and
 * codegen_async.c's subtree_has_timed_sock_read / subtree_has_sock_read /
 * the three dispatch sites that pick emit_async_socket_read_park. A name
 * test at any ONE of them would admit the shape at the gate and never reach
 * its emitter -- the gate/emitter drift class. */
bool
node_is_sock_read_call(const velo_ast_node_t *n)
{
    return socket_call_named(n, "sock_read", 9) ||
           socket_call_named(n, "sock_read_bytes", 15);
}

/* The write twin of node_is_sock_read_call: `sock_write`,
 * `sock_write_bytes` or the framed `sock_send` (node_is_sock_send_call),
 * timed or not: one write park and one set of task members. Readers:
 * node_is_socket_park, node_has_sockets, task_has_sock_write,
 * emit_async_socket_park_any_into, socket_park_bind_ok. */
bool
node_is_sock_write_call(const velo_ast_node_t *n)
{
    return socket_call_named(n, "sock_write", 10) ||
           socket_call_named(n, "sock_write_bytes", 16) ||
           node_is_sock_send_call(n);
}

/* `sock_send`: the write park in its framed mode (one length-prefixed frame,
 * a None result, every failure a fault). Readers: node_is_sock_write_call,
 * emit_async_socket_write_park_into. */
bool
node_is_sock_send_call(const velo_ast_node_t *n)
{
    return socket_call_named(n, "sock_send", 9);
}

/* Every `accept` call: `accept(s)` or `accept(s, timeout=...)`, both of type
 * `Socket ! IoError` and lowered by the one accept emitter (an absent keyword
 * is no deadline). `node_is_socket_park` matches "accept" BY NAME alone, so
 * this is what splits it from sock_recv at each socket-park dispatch. */
bool
node_is_accept_call(const velo_ast_node_t *n)
{
    return socket_call_named(n, "accept", 6) &&
           (n->items.count == 1 || n->items.count == 2);
}

/* Does @p d -- an ALREADY-RESOLVED callee declaration, possibly NULL -- bind
 * to a PARKING registry row, and to which kind? The one place the row-to-kind
 * read happens, shared by every caller below regardless of how each one gets
 * its declaration (through `cg`/`mod`, or straight off the checker's own
 * `resolved_decl` stamp with neither). */
static velo_nat_park_t
tls_park_kind_of_decl(const velo_ast_node_t *d)
{
    if (d == NULL || d->b != NULL) {
        return VELO_NAT_PARK_NONE;
    }
    int row = velo_lang_meta_native_index(d);
    if (row < 0) {
        return VELO_NAT_PARK_NONE;
    }
    velo_nat_park_t k = velo_lang_native_at(row)->park;
    return velo_nat_park_is_tls(k) ? k : VELO_NAT_PARK_NONE;
}

/* The AUTHORITATIVE test: does @p call resolve to a body-less declaration bound
 * to a PARKING registry row, and to which kind? Read by the gate's shape rule
 * and by the emitter dispatch, where a wrong answer is a mis-lowering rather
 * than a conservative over-classification -- a user task named `read_tls` must
 * reach its own plain-call path, not the TLS park emitter.
 *
 * KEYED ON THE RESOLVED DECLARATION'S REGISTRY ROW, never on @p call's own
 * callee NAME. A PRIOR version of this function cheap-rejected
 * on a bare NAME table FIRST ("@p call's callee text is not one of the five
 * stdlib names -- skip the decl lookup"), which was backwards:
 * `@native[module="tls", name="read_tls"]` binds a declaration to the
 * registry row by `name=`, and a program is free to declare that row under
 * ANY task name (`task my_read(c: TlsConn, max: int) -> str ! TlsError`,
 * bound to the exact same `read_tls` row `read_tls_bytes` already shares).
 * The cheap reject made every OTHER reader here (native_expr_ok's
 * parking-decline arm, tls_park_bind_ok, match_subject_park_kind,
 * node_has_socket_park's node_is_tls_wait_park_of, ...) blind to that renamed
 * row too: a nested-call operand on a renamed binding skipped the decline
 * arm, fell through as an ordinary native call, and reached the expression
 * emitter's NULL-cname arm -- cg_fail instead of a clean CG_DECLINE (measured:
 * docs/bytes-design.md's S4 teeth-check hit this exact hole on the
 * `read_tls_bytes`/`write_tls_bytes` twins before the removed table even knew
 * their names). callee_task_decl is NULL-safe and already the cost every
 * direct emitter dispatch site pays per call (codegen.c's is_native_call
 * resolution), so there is no cheap check left to skip -- the row IS the
 * test. */
velo_nat_park_t
tls_park_kind_of(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call)
{
    return tls_park_kind_of_decl(callee_task_decl(cg, mod, call));
}

/* The cg/mod-LESS twin of tls_park_kind_of, for a walker with no module id in
 * scope (node_is_builtin_eu_family's TLS arm, codegen_eq.c). A bare-NAME table
 * misses a renamed row, with a WORSE consequence here -- the arm decides
 * whether the row's `velo_cgeu_*_TlsError` typedef and the program-wide
 * `velo__err` latch (program_has_tls) get emitted at all, and missing a genuine
 * one does not fail loudly: `--emit-c` exits 0 and the generated C fails to
 * compile, `unknown type name 'velo_cgeu_str_TlsError_N'`, on a program whose
 * only `tls` calls are renamed).
 *
 * Resolves purely off the checker's own stamp (`call->resolved_decl`, set at
 * `check_task_sig_call` -- see callee_task_decl's own doc), which covers every
 * call this file ever reaches: `codegen_emit` always runs the recording
 * check first. `callee_task_decl`'s OWN fallback re-derivation (for a
 * hypothetical checker-less caller, which this library has none of in
 * production) is the one thing this cg-less twin cannot do, since that
 * fallback resolves a dotted call through the module graph and needs `mod`
 * to do it -- an unreached gap already, not one this function opens. */
velo_nat_park_t
tls_park_kind_of_resolved(const velo_ast_node_t *call)
{
    if (!call_is_user_task(call)) {
        return VELO_NAT_PARK_NONE;
    }
    return tls_park_kind_of_decl(call->resolved_decl);
}

/* A `match` whose SUBJECT is itself a parking `tls` operation -- `match
 * handshake_tls(c):` written directly, rather than the `x = handshake_tls(c)`
 * / `match x:` spelling `examples/tls_echo.velo` uses.
 *
 * WHY IT IS A PREDICATE AND NOT AN INLINE TEST: a park is a park wherever it
 * stands, so four independent families have to agree that this ONE subject
 * position holds one. Written inline they are four copies keyed on the same
 * axis -- the drift shape CLAUDE.md's named-predicate rule exists for -- and
 * the cost of a disagreement here is not a decline: it is an emitted
 * `return VELO_TASK_IO_WAIT` with no resume state reserved for it, or with no
 * io manifest declaring the task an fd waiter.
 *
 * READERS:
 *   - native_stmt_ok's MATCH arm and native_async_match_ok
 *     (codegen_gate_stmt.c / codegen_gate_park.c): ADMIT this subject, which
 *     native_expr_ok refuses on its own -- a parking row's `cname` is NULL, so
 *     there is no plain C symbol to call, and reading it was the emitter NULL
 *     deref this admission replaced;
 *   - native_block_park_count (codegen_async_census.c): ONE resume state for
 * it, the same +1 the `x = <op>(...)` binding contributes;
 *   - node_has_socket_park (codegen_async_top.c): the run_fn's IO_WAITER flag
 * and io manifest, for the three kinds that actually wait;
 *   - emit_goto_match_subject (codegen_async_branch.c): the emission -- the
 * subject temp is filled by emit_async_tls_park, the SAME walker the binding
 * goes through, rather than by lower_native_expr.
 *
 * node_has_async_impl deliberately has NO arm: it already asks tls_park_kind_of
 * about every node it walks, so a subject park already makes its task async.
 *
 * AUTHORITATIVE (tls_park_kind_of), not the syntactic bare-name test: a user
 * task named `read_tls` in a `match` subject must reach its own plain-call
 * path. Every reader here has cg/mod, so none of them needs the syntactic
 * form's excuse. */
velo_nat_park_t
match_subject_park_kind(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *match)
{
    if (match == NULL || match->kind != VELO_AST_MATCH) {
        return VELO_NAT_PARK_NONE;
    }
    return tls_park_kind_of(cg, mod, match->a);
}

/* A HOISTED sync call to a PARKING velo task -- a `match` SUBJECT (`match
 * read_request_tls(c):`) or a bare DISCARDED statement
 * (`write_response_tls(c, route(m, req))`), rather than the `r =
 * read_request_tls(c)` / `match r:` (or `r = ...; <discard r>`) spelling. The
 * LET form is the sync-call-to-async ruling's own root (call_to_async_ok);
 * this is the SAME root in the two other positions a park walker can host
 * it, both taking the identical declare-then-fill shape because neither has
 * a plain C symbol to call.
 *
 * WHY IT IS A PREDICATE AND NOT AN INLINE TEST -- the same argument
 * match_subject_park_kind above carries, and for the same reason: several
 * independent families have to agree that a given subject/statement position
 * holds a root-position call. Written inline they are copies on one axis, and
 * a disagreement here is not a decline: it is a spawn against a nursery the
 * owner-shape predicate never minted, or an await with no resume state
 * reserved for it.
 *
 * READERS:
 *   - native_stmt_ok's MATCH and EXPR_STMT arms, and native_async_match_ok
 *     (codegen_gate_stmt.c / codegen_gate_park.c): ADMIT the hoist, which
 *     native_expr_ok refuses on its own -- an async callee lowers only as a
 *     state-machine run_fn, so there is no plain C symbol to call (the
 *     fence-lift probe emitted exactly that implicit declaration); the
 *     Domain-body gate (codegen_gate_domain.c) admits an EXPR_STMT hoist the
 *     same way its LET/ASSIGN CPLX-LOOP-ROOT arm already admits a binding;
 *   - stmt_is_async_call_root (this file): the OWNER SHAPE and, through it,
 *     the program-wide futures / fallible latches. Without this term the task
 *     minted no nursery and no future pool while the emitter spawned into
 *     both;
 *   - collect_spawn_futures (codegen_async.c): the SYNTHETIC future temp, so
 *     it exists as a persisted `velo_future_t *` member;
 *   - native_block_park_count (codegen_async_census.c): ONE resume state for
 * it, the same +1 the `x = f(...)` binding contributes (the spawn mints, the
 *     immediate await parks);
 *   - emit_goto_match_subject / emit_async_discard_call (codegen_async_branch.c
 * / codegen_async_await.c): the emission -- the temp (the match's own, or a
 * discarded call's anonymous one) is filled by lower_native_async_call_root +
 * the await park, the SAME two halves the binding goes through.
 *
 * Two more POSITIONS are admitted, an `if`/`elif` CONDITION and a
 * `return` VALUE (the WHOLE condition/value), and with them these readers:
 *   - native_stmt_ok's IF and RETURN arms, native_async_if_ok and
 *     native_domain_if_ok (codegen_gate_stmt.c / codegen_gate_park.c /
 *     codegen_gate_domain.c), and the Domain-body root term (`ds_root`,
 *     task_inst_is_native_impl): ADMIT it;
 *   - native_if_park_count and native_block_park_count's CG_STMT_RETURN arm
 *     (codegen_async.c): +1 resume state each;
 *   - emit_async_call_subst_open (codegen_async_await.c, from emit_async_if,
 * the branch walker's RETURN arm and the task-top statement loop): the emission
 * -- the call is parked into a `velo__hcall<N>` temp and the statement then
 * reads it through the cg->call_subst seam.
 *
 * @p st is the MATCH, EXPR_STMT, IF or RETURN node itself (`st->a` is the
 * call in every case). A `-> None` callee is admitted ONLY for the
 * EXPR_STMT position (`allow_void` below): there is no destination to read
 * into when the whole result is thrown away, mirroring
 * stmt_is_complex_none_call's identical carve-out for a runtime="complex"
 * `@extern`'s None return. A MATCH subject never takes this arm -- matching
 * on a None-typed subject is refused by the checker already, so
 * call_to_async_ok_ex's ordinary result fence is the only one that could
 * ever admit it there, and it never does.
 *
 * A DOTTED CALLEE (`a.go()`, a struct METHOD, including
 * a tag-selected protocol dispatch, or `m.go()`, a module member) IS ADMITTED,
 * on the same terms an IDENT callee always was: the synthetic future temp is
 * keyed on the callee node's own `text` (inline_spawn_future_name, the
 * bare-None-complex park's own key), which is the ATTR node's member NAME for
 * a dotted call, and each statement's key folds in its own site, so two
 * modules' `go` never share a temp. This is safe because
 * `task_boundary_needs_proto_copy` asks the boundary-crossing question of
 * every reachable child-shaped method (a FALLIBLE method's error half
 * references `velo_cgproto_copy`), not only the hoisted-position ones.
 *
 * ONE SHAPE IS STILL REFUSED HERE rather than at the emitter, structurally,
 * for EITHER position:
 *   - A runtime="complex" `@extern`. Its await reads one of two BESPOKE
 *     payload shapes (the raw 8-byte scalar/handle fulfil, or Slice B's
 *     by-value C record through emit_await_complex_struct_result), and the
 *     second writes through a velo LOCAL's name; the hoisted temp is not
 *     one, so admitting it would need that read to take a destination too.
 *     Deliberately left for the slice that has a complex-extern fixture to
 *     prove it on -- the binding position serves such a callee today. (Its
 *     OWN `-> None` shape is a bare statement too, but rides a completely
 *     separate predicate, stmt_is_complex_none_call, since GIR1 predates this
 *     one and dispatches, not spawns.)
 * Either declines by name at the gates above, through the subject-expression
 * message (a parking METHOD gets its own, "the method has no plain symbol",
 * from the expression gate's earlier arm). */
bool
hoisted_async_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    /* an `if`/`elif` CONDITION and a `return` VALUE are the same
     * root in two more positions — the walker hoists the call into a temp
     * at the statement's own park point (emit_async_call_subst_open) and the
     * statement then reads the temp (the call_subst seam). The WHOLE
     * condition / value only: a park mid-expression (`return f(x) + 1`)
     * still has nowhere to hoist to. */
    if (st == NULL ||
        (st->kind != VELO_AST_MATCH && st->kind != VELO_AST_EXPR_STMT &&
         st->kind != VELO_AST_IF && st->kind != VELO_AST_RETURN)) {
        return false;
    }
    const velo_ast_node_t *call = st->a;
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL ||
        call->a->text == NULL || call->a->text_len == 0) {
        return false;
    }
    /* An IDENT callee (a flat task) or a DOTTED one (a method, a protocol
     * dispatch, a module member). Either carries the `text` the synthetic
     * future temp is keyed on. */
    if (call->a->kind != VELO_AST_IDENT && call->a->kind != VELO_AST_ATTR) {
        return false;
    }
    if (node_is_complex_extern_call(cg, mod, call)) {
        return false;
    }
    if (node_is_fnval_async_call(cg, call)) {
        /* Its in-place arm writes the binding: the park hoist binds it. */
        return false;
    }
    return call_to_async_ok_ex(cg, mod, call,
                               /*allow_void=*/st->kind == VELO_AST_EXPR_STMT);
}

/* A call to the channel builtin named @p name (Chan / send / recv / close),
 * IDENT callee, that is NOT a user task (or struct constructor) shadowing
 * that name — the checker resolves shadowing on the CALL's own `aux`
 * (typecheck.c's `name_eq(callee, ...)` sites, guarded by `!shadowed`, the
 * same way compiler.c's VM builtin-call arms guard on `!ushadow`), and
 * `call_is_user_task` reads that tag back — a resolution THROUGH THE
 * DECLARATION rather than a second, bare-name derivation of it, the same
 * principle `tls_park_kind_of`/`callee_task_decl` follow for their own name
 * families. A MODULE-QUALIFIED user call (`m.send(...)`) is excluded for a
 * simpler reason: its callee is an ATTR, not an IDENT, so it never reaches
 * the name comparison below at all.
 *
 * This is the ONE predicate every reader in this file (and the codegen_gate*.c
 * family's own) builds on — before this fold, a `task send`/`recv`/
 * `Chan` in scope had its body silently dropped and its own call sites
 * lowered to the builtin instead, because each of chan_call_named's ~15
 * readers had to remember its own `!call_is_user_task` guard and several
 * structural ones never did — most importantly the two `lower_native_expr`
 * emission arms that turn `Chan(...)`/`send(...)` into C, which is where the
 * silent drop actually happened. codegen_gate_spawn.c's `stmt_chan_mint_name`
 * had drifted further still: a hand-rolled `"Chan"` byte comparison instead of
 * a call to this predicate at all.
 *
 * The guard must recognise a DECLARED task but not a LOCAL holding a function
 * value — `send: (int) -> int = lambda v: v + 7; send(3)` matched by bare name
 * here and then failed native_expr_ok's `send` arm on arity, an OVER-DECLINE
 * (measured: `tools/parity.sh` reports EMIT DECLINED, exit 3). `ctype_of(n->a)
 * != CT_FUNC` is the added exclusion: the checker resolves an IDENT callee
 * through a local/param/global name (`sym_find`) BEFORE it ever reaches a
 * builtin arm (typecheck.c's `check_call`), and the ONLY place that stamps a
 * callee IDENT's `rtype` to `TY_FUNC` is that same resolution
 * (`record_node_type(tc, callee, csym->ty)` in the `csym != NULL` branch) — a
 * genuine builtin callee is never `check_expr`'d, so its `rtype` stays NULL
 * and `ctype_of` reads CT_OTHER. Reading it back is therefore a resolution
 * through the checker's own stamp, the same authority `call_is_user_task`
 * already reads back for a declared task, not a second bare-name derivation.
 * Native closures take any native signature
 * (a `(Chan[int], int) -> int` value is native), so this exclusion is what
 * keeps a function VALUE named like the builtin from mis-lowering.
 * `call_is_unshadowed` and `socket_call_named` carry the identical
 * guard — see their own doc comments. */
bool
chan_call_named(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT && n->a->text_len == len &&
           memcmp(n->a->text, name, len) == 0 && !call_is_user_decl(n) &&
           ctype_of(n->a) != CT_FUNC;
}

/* `recv(ch)` — the blocking channel op that parks the task on the channel's
 * wake future until a value is available — OR `ask(ch, v)` on a request
 * channel, which parks the same way on its reply and
 * DELIVERS a value exactly as a recv does: the same one resume state, the
 * same by-ref region adopt, the same bind/discard/match-subject positions,
 * the same emitter (emit_async_recv_park_into, whose ask arm posts the call
 * first). Folding it in HERE is what makes every recv gate and walker answer
 * for an ask by construction rather than by a parallel arm each — the
 * call's rtype is the REPLY type, which is what every reader of a recv's
 * delivered value reads. Readers that must tell them apart ask
 * node_is_chan_ask. */
bool
node_is_chan_recv(const velo_ast_node_t *n)
{
    return chan_call_named(n, "recv", 4) || node_is_chan_ask(n);
}

/* @ref node_is_timed_recv (codegen_classify_internal.h). */
bool
node_is_timed_recv(const velo_ast_node_t *n)
{
    return (chan_call_named(n, "recv", 4) && n->items.count == 2) ||
           (node_is_chan_ask(n) && n->items.count == 3);
}

/* @ref timed_recv_timeout_kw (codegen_classify_internal.h). */
const velo_ast_node_t *
timed_recv_timeout_kw(const velo_ast_node_t *n)
{
    return n->items.items[n->items.count - 1];
}

static velo_ast_visit_t
node_has_timed_recv_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return node_is_timed_recv(n) ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* @ref node_has_timed_recv (codegen_classify_internal.h). */
bool
node_has_timed_recv(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_timed_recv_visit, NULL);
}

/* @ref recv_payload_ctype (codegen_classify_internal.h). */
cg_ctype_t
recv_payload_ctype(const velo_ast_node_t *n)
{
    return ctype_of_type(recv_payload_type(n));
}

/* @ref recv_payload_type (codegen_classify_internal.h). */
const struct velo_lang_type *
recv_payload_type(const velo_ast_node_t *n)
{
    if (node_is_timed_recv(n) && n->rtype != NULL &&
        n->rtype->kind == VELO_LT_ERRUNION) {
        return n->rtype->elem;
    }
    return n->rtype;
}

/* @ref node_is_chan_for (codegen_classify_internal.h). */
bool
node_is_chan_for(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_FOR && n->b != NULL &&
           n->b->rtype != NULL && ctype_of(n->b) == CT_CHAN;
}

/* @ref node_is_file_for (codegen_classify_internal.h). */
bool
node_is_file_for(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_FOR && !n->flag && n->b != NULL &&
           n->items.count == 0 && n->b->rtype != NULL &&
           ctype_of(n->b) == CT_FILE;
}

/* @ref chan_for_elem_type (codegen_classify_internal.h). */
const struct velo_lang_type *
chan_for_elem_type(const velo_ast_node_t *n)
{
    if (!node_is_chan_for(n)) {
        return NULL;
    }
    const struct velo_lang_type *cht = tsubst_resolve(n->b->rtype);
    return cht != NULL ? tsubst_resolve(cht->elem) : NULL;
}

/* @ref chan_for_elem_byref (codegen_classify_internal.h). */
bool
chan_for_elem_byref(const velo_ast_node_t *n)
{
    const struct velo_lang_type *elem = chan_for_elem_type(n);
    if (elem == NULL) {
        return false;
    }
    return chan_payload_keeps_region(ctype_of_type(elem));
}

/* @ref chan_payload_rides_envelope (codegen_classify_internal.h). */
bool
chan_payload_rides_envelope(cg_ctype_t ct)
{
    bool proto = false;
    return ct == CT_TUPLE || ct == CT_OPTIONAL ||
           boundary_value_is_byref(ct, &proto);
}

/* @ref chan_payload_is_counted (codegen_classify_internal.h). */
bool
chan_payload_is_counted(cg_ctype_t ct)
{
    return ct == CT_CHAN;
}

/* @ref chan_payload_is_word (codegen_classify_internal.h). */
bool
chan_payload_is_word(cg_ctype_t ct)
{
    return ct_is_scalar(ct) || ct == CT_ENUM;
}

/* @ref chan_payload_keeps_region (codegen_classify_internal.h). */
bool
chan_payload_keeps_region(cg_ctype_t ct)
{
    return ct != CT_OPTIONAL && chan_payload_rides_envelope(ct);
}

/* @ref chan_byval_payload_cname_buf (codegen_classify_internal.h). */
bool
chan_byval_payload_cname_buf(const cg_t *cg, const struct velo_lang_type *t,
                             char *buf, size_t cap)
{
    switch (ctype_of_type(t)) {
    case CT_TUPLE:
        return tup_cname_buf(cg, t, buf, cap);
    case CT_OPTIONAL:
        return opt_cname_buf(cg, t, buf, cap);
    default:
        return false;
    }
}

/* `ask(ch, v)` on a request channel: post v with a reply
 * future, then park until the receiver's reply; `ask(ch, v, timeout=d)`
 * bounds both waits (node_is_timed_recv). */
bool
node_is_chan_ask(const velo_ast_node_t *n)
{
    return chan_call_named(n, "ask", 3) &&
           (n->items.count == 2 ||
            (n->items.count == 3 && n->items.items[2]->kind == VELO_AST_KWARG));
}

/* `reply(ch, v)` on a request channel: answer the call the
 * task's last recv on ch took. Never parks, but needs the TASK (its owed
 * replies live in the task struct), so it rides the async classification
 * the way a channel close does — see node_has_async_impl. */
bool
node_is_chan_reply(const velo_ast_node_t *n)
{
    return chan_call_named(n, "reply", 5) && n->items.count == 2;
}

/* Whether the channel EXPRESSION @p chn is a request channel
 * (`Chan[Req, Resp]`) — velo_lang_chan_type_is_request on its resolved
 * static type, the one predicate the VM compiler reads too. */
bool
node_chan_is_request(const velo_ast_node_t *chn)
{
    return chn != NULL &&
           velo_lang_chan_type_is_request(tsubst_resolve(chn->rtype));
}

/* The TYPE a value-carrying channel op ships across: a send's or an ask's
 * value is the channel's request ELEMENT, a reply's is the channel type's
 * REPLY (its key). NULL for anything else. */
const struct velo_lang_type *
chan_op_payload_type(const velo_ast_node_t *n)
{
    if (n == NULL || (n->items.count != 2 && !node_is_chan_ask(n))) {
        return NULL;
    }
    const struct velo_lang_type *ct = tsubst_resolve(n->items.items[0]->rtype);
    if (ct == NULL) {
        return NULL;
    }
    if (node_is_chan_reply(n)) {
        return tsubst_resolve(ct->key);
    }
    if (chan_call_named(n, "send", 4) || node_is_chan_ask(n)) {
        return tsubst_resolve(ct->elem);
    }
    return NULL;
}

/* A channel op that touches a REQUEST channel's call machinery — an ask, a
 * reply, or a recv on a request channel. Drives the program-wide latch
 * (native_has_reqchan) that gives every async task struct its request state
 * and the emitted C velo/lang/reqchan.h. */
bool
node_is_reqchan_op(const velo_ast_node_t *n)
{
    return node_is_chan_ask(n) || node_is_chan_reply(n) ||
           (chan_call_named(n, "recv", 4) && n->items.count == 1 &&
            node_chan_is_request(n->items.items[0]));
}

/* `close(ch)` — the CHANNEL endpoint drop, and nothing else: not the
 * File/Socket close the name also means (type-dispatched on the arg). The
 * one predicate every codegen site shares. */
bool
node_is_chan_close(const velo_ast_node_t *n)
{
    return chan_call_named(n, "close", 5) && n->items.count == 1 &&
           ctype_of(n->items.items[0]) == CT_CHAN;
}

/* A channel SEND in statement position — the only position a send lowers (a
 * by-ref send builds a region + envelope, so it is not an expression). ONE
 * spelling for every site that has to recognise a send statement — the gates,
 * the count family, and both emission chokepoints. */
bool
stmt_is_chan_send(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
           chan_call_named(st->a, "send", 4) && st->a->items.count == 2;
}

/* A channel CLOSE in statement position — `close(ch)` as a bare EXPR_STMT.
 * node_is_chan_close takes the unwrapped CALL; this is the statement-shaped
 * twin stmt_is_chan_send already has, needed because a Domain-body (and any
 * branch/loop body it recurses into) walks STATEMENTS, not bare calls.
 * close never parks (node_has_async_impl's count_close is why the
 * SYNC emitter already lowers a top-level `close(ch)` with no walker arm at
 * all — see lower_native_stmt's EXPR_STMT case), so admitting this shape in
 * a Domain body needs no new emission, only a gate/emitter arm that catches
 * it BEFORE the generic node_has_async_or_call net that otherwise reads the
 * close call itself as an unhandled park. */
bool
stmt_is_chan_reply(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
           node_is_chan_reply(st->a);
}

bool
stmt_is_chan_close(const velo_ast_node_t *st)
{
    return st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
           node_is_chan_close(st->a);
}

/* A bounded-program SEND statement — the park-point shape shared by the
 * count family, the top-level statement loop, the branch walker, and the
 * generator walker's fail-loudly net (four textual copies drifted apart on
 * the first cut — review S4). */
bool
stmt_is_bounded_send_park(const cg_t *cg, const velo_ast_node_t *st)
{
    return cg->native_has_chan_cap && stmt_is_chan_send(st);
}

/* A File read builtin: what must fill before its value can be taken. */
static bool
call_is_file_read(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL &&
           (call_is_unshadowed(n, "read", 4) ||
            call_is_unshadowed(n, "readline", 8) ||
            call_is_unshadowed(n, "lines", 5));
}

static bool
node_is_pipe_io(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_CALL &&
           (((call_is_print(cg, mod, n) || call_is_unshadowed(n, "write", 5)) &&
             !cg_io_no_park(cg, n)) ||
            call_is_file_read(n));
}

bool
cg_io_no_park(const cg_t *cg, const velo_ast_node_t *call)
{
    return velo_lang_nopark_plan_has(cg->nopark, call);
}

size_t
cg_io_no_park_count(const cg_t *cg)
{
    return velo_lang_nopark_plan_count(cg->nopark);
}

void
cg_nopark_io_build(cg_t *cg)
{
    cg_nopark_io_fini(cg);
    if (velo_lang_nopark_plan_create(cg->prog, cg->native_has_pipe,
                                     &cg->nopark) != VELO_SUCCESS) {
        cg_fail(cg, cg->prog, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory building the no-park write plan");
    }
}

void
cg_nopark_io_fini(cg_t *cg)
{
    velo_lang_nopark_plan_destroy(cg->nopark);
    cg->nopark = NULL;
}

typedef struct {
    const cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *root;
} node_pipe_io_q_t;

/* In a print or write's arguments: another File operation has no fill or
 * drain of its own, and a park would run between render and drain. */
static velo_ast_visit_t
node_has_nested_park_visit(const velo_ast_node_t *n, void *ctx)
{
    const node_pipe_io_q_t *q = ctx;
    if (n != q->root && (node_is_pipe_io(q->cg, q->mod, n) ||
                         n->kind == VELO_AST_AWAIT || node_is_chan_recv(n))) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_is_file_read_site(const cg_t *cg, const velo_ast_node_t *n)
{
    return call_is_file_read(n) && cg_file_site(cg, n);
}

bool
node_is_pipe_read(const cg_t *cg, const velo_ast_node_t *n)
{
    return cg->native_has_pipe && call_is_file_read(n);
}

bool
node_is_pipe_write(const cg_t *cg, const velo_ast_node_t *n)
{
    return cg->native_has_pipe && n != NULL && n->kind == VELO_AST_CALL &&
           call_is_unshadowed(n, "write", 5) && !cg_io_no_park(cg, n);
}

typedef struct {
    const cg_t *cg;
} unhoisted_q_t;

static velo_ast_visit_t
read_site_visit(const velo_ast_node_t *n, void *ctx)
{
    const unhoisted_q_t *q = ctx;
    return node_is_file_read_site(q->cg, n) ? VELO_AST_VISIT_STOP
                                            : VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
unhoisted_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *head = n->kind == VELO_AST_IF ||
                                          n->kind == VELO_AST_WHILE ||
                                          n->kind == VELO_AST_MATCH
                                      ? n->a
                                  : n->kind == VELO_AST_FOR ? n->b
                                                            : NULL;
    return head != NULL && velo_ast_visit(head, read_site_visit, ctx)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
node_has_unhoisted_file_read(const cg_t *cg, const velo_ast_node_t *n)
{
    unhoisted_q_t q = {cg};
    return n != NULL && velo_ast_visit(n, unhoisted_visit, &q);
}

const velo_ast_node_t *
stmt_io_park_read(const velo_ast_node_t *st)
{
    const velo_ast_node_t *rhs =
        st->kind == VELO_AST_EXPR_STMT                            ? st->a
        : st->kind == VELO_AST_LET || st->kind == VELO_AST_ASSIGN ? st->b
                                                                  : NULL;
    return call_is_file_read(rhs) ? rhs : NULL;
}

const struct velo_lang_native *
call_offload_row(const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = call != NULL && call->kind == VELO_AST_CALL
                                   ? call->resolved_decl
                                   : NULL;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b != NULL) {
        return NULL;
    }
    int row = velo_lang_meta_native_index(d);
    const velo_lang_native_t *nr = row >= 0 ? velo_lang_native_at(row) : NULL;
    return nr != NULL && nr->offload != NULL ? nr : NULL;
}

bool
call_is_open_site(const cg_t *cg, const velo_ast_node_t *call)
{
    return call != NULL && call->kind == VELO_AST_CALL &&
           cg_file_site(cg, call) && call_is_unshadowed(call, "open", 4);
}

static velo_ast_visit_t
open_site_visit(const velo_ast_node_t *n, void *ctx)
{
    return call_is_open_site((const cg_t *)ctx, n) ? VELO_AST_VISIT_STOP
                                                   : VELO_AST_VISIT_DESCEND;
}

bool
cg_has_open_site(const cg_t *cg)
{
    return cg_has_file_sites(cg) &&
           velo_ast_visit(cg->prog, open_site_visit, (void *)cg);
}

const velo_lang_offload_ops_t *
call_offload_ops(const velo_ast_node_t *call)
{
    if (call_is_unshadowed(call, "open", 4)) {
        return velo_lang_native_at(velo_lang_native_find("open", 4))->offload;
    }
    const velo_lang_native_t *nr = call_offload_row(call);
    return nr != NULL ? nr->offload : NULL;
}

const velo_ast_node_t *
stmt_offload_call(const cg_t *cg, const velo_ast_node_t *st)
{
    const velo_ast_node_t *c =
        st == NULL                                                ? NULL
        : st->kind == VELO_AST_EXPR_STMT                          ? st->a
        : st->kind == VELO_AST_LET || st->kind == VELO_AST_ASSIGN ? st->b
                                                                  : NULL;
    if (c != NULL && c->kind == VELO_AST_TRYPROP &&
        st->kind != VELO_AST_EXPR_STMT && call_is_open_site(cg, c->a)) {
        return c->a; /* `f = open(p) !` */
    }
    return cg_file_site(cg, c) &&
                   (call_offload_row(c) != NULL || call_is_open_site(cg, c))
               ? c
               : NULL;
}

typedef struct {
    const cg_t *cg;
    bool steps; /* only a site whose row steps */
} offload_site_q_t;

static velo_ast_visit_t
offload_site_visit(const velo_ast_node_t *n, void *ctx)
{
    const offload_site_q_t *q = ctx;
    if (n->kind == VELO_AST_TASK_DECL || n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* another task's sites */
    }
    const velo_ast_node_t *c = stmt_offload_call(q->cg, n);
    return c != NULL && (!q->steps || call_offload_ops(c)->step != NULL)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
task_has_offload_site(const cg_t *cg, const velo_ast_node_t *task)
{
    offload_site_q_t q = {cg, false};
    return task != NULL && task->b != NULL &&
           velo_ast_visit(task->b, offload_site_visit, &q);
}

bool
task_has_step_site(const cg_t *cg, const velo_ast_node_t *task)
{
    offload_site_q_t q = {cg, true};
    return task != NULL && task->b != NULL &&
           velo_ast_visit(task->b, offload_site_visit, &q);
}

bool
node_is_served_op(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL &&
           velo_ast_call_kind_applies(n) &&
           velo_ast_call_kind_is_served_op(n->aux);
}

const velo_ast_node_t *
stmt_served_call(const velo_ast_node_t *st)
{
    const velo_ast_node_t *c =
        st == NULL                       ? NULL
        : st->kind == VELO_AST_EXPR_STMT ? st->a
        : st->kind == VELO_AST_LET       ? st->b
        : st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
                st->a != NULL && st->a->kind == VELO_AST_IDENT
            ? st->b
            : NULL;
    return node_is_served_op(c) ? c : NULL;
}

static velo_ast_visit_t
served_site_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_TASK_DECL || n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* another task's sites */
    }
    return node_is_served_op(n) ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

bool
task_has_served_site(const velo_ast_node_t *task)
{
    return task != NULL && task->b != NULL &&
           velo_ast_visit(task->b, served_site_visit, NULL);
}

bool
cg_has_file_sites(const cg_t *cg)
{
    return cg->n_file_sites > 0;
}

bool
cg_file_site(const cg_t *cg, const velo_ast_node_t *n)
{
    (void)cg;
    return velo_lang_file_park_site(n);
}

bool
cg_file_for_parks(const cg_t *cg, const velo_ast_node_t *n)
{
    return node_is_file_for(n) && (cg->native_has_pipe || cg_file_site(cg, n));
}

const velo_ast_node_t *
stmt_io_park_write(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (st->kind == VELO_AST_EXPR_STMT) {
        const velo_ast_node_t *c = st->a;
        return c != NULL && c->kind == VELO_AST_CALL &&
                       (call_is_print(cg, mod, c) ||
                        call_is_unshadowed(c, "write", 5))
                   ? c
                   : NULL;
    }
    /* `n = write(f, s)` as a LET: the count binds, then the statement drains.
     * Only a LET: an existing name would be stored before the park, where the
     * VM stores after it, and a defer or a cancel can tell. */
    const velo_ast_node_t *c = st->b;
    bool bound = st->kind == VELO_AST_LET;
    return bound && c != NULL && c->kind == VELO_AST_CALL &&
                   call_is_unshadowed(c, "write", 5)
               ? c
               : NULL;
}

bool
stmt_is_io_park(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    if (stmt_offload_call(cg, st) != NULL) {
        return true;
    }
    if (!cg->native_has_pipe) {
        /* The file latch: the plan's site, and nothing else (the plan
         * already holds the operand and nesting rules this arm states). */
        const velo_ast_node_t *rd = stmt_io_park_read(st);
        if (rd != NULL) {
            return cg_file_site(cg, rd);
        }
        return st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
               cg_file_site(cg, st->a);
    }
    const velo_ast_node_t *rd = stmt_io_park_read(st);
    if (rd != NULL) {
        /* The fill names the operands once more: they must re-read. */
        for (size_t i = 0; i < rd->items.count; i++) {
            const velo_ast_node_t *a = rd->items.items[i];
            if (a->kind != VELO_AST_INT && !chan_park_operand_ok(a)) {
                return false;
            }
        }
        return true;
    }
    const velo_ast_node_t *call = stmt_io_park_write(cg, mod, st);
    if (call == NULL || cg_io_no_park(cg, call)) {
        return false;
    }
    node_pipe_io_q_t q = {cg, mod, call};
    return !velo_ast_visit(call, node_has_nested_park_visit, &q);
}

static bool
node_is_file_loop(const velo_ast_node_t *n)
{
    const velo_ast_node_t *it = n->kind == VELO_AST_FOR             ? n->b
                                : n->kind == VELO_AST_COMPREHENSION ? n->c
                                                                    : NULL;
    return it != NULL && ctype_of(it) == CT_FILE;
}

static velo_ast_visit_t
node_has_stray_pipe_io_visit(const velo_ast_node_t *n, void *ctx)
{
    const node_pipe_io_q_t *q = ctx;
    if (n->kind == VELO_AST_DEFER) {
        node_pipe_io_q_t in = {q->cg, q->mod, NULL};
        return velo_ast_visit(n, node_has_nested_park_visit, &in)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    if ((n->kind == VELO_AST_EXPR_STMT || n->kind == VELO_AST_LET ||
         n->kind == VELO_AST_ASSIGN) &&
        stmt_is_io_park(q->cg, q->mod, n)) {
        return VELO_AST_VISIT_SKIP;
    }
    if (node_is_file_for(n)) {
        return VELO_AST_VISIT_DESCEND; /* its loop head is the fill */
    }
    return node_is_pipe_io(q->cg, q->mod, n) || node_is_file_loop(n)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
node_has_stray_pipe_io(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    node_pipe_io_q_t q = {cg, mod, NULL};
    return velo_ast_visit(n, node_has_stray_pipe_io_visit, &q);
}

/* A `pipe()` mint: drives the program-wide pipe latch. */
static velo_ast_visit_t
node_has_pipe_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_CALL && call_is_unshadowed(n, "pipe", 4)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
node_has_pipe(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_pipe_visit, NULL);
}

static velo_ast_visit_t
node_has_set_stdio_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_CALL &&
                   (call_is_unshadowed(n, "set_stdin", 9) ||
                    call_is_unshadowed(n, "set_stdout", 10) ||
                    call_is_unshadowed(n, "set_stderr", 10))
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
node_has_set_stdio(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_set_stdio_visit, NULL);
}

/* A BOUNDED mint — `Chan(N)` / `Chan(cap=N)`. Drives the program-wide
 * chan-cap latch. */
static bool
node_is_chan_cap_mint(const velo_ast_node_t *n)
{
    return chan_call_named(n, "Chan", 4) && n->items.count == 1;
}

static velo_ast_visit_t
node_has_chan_cap_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_chan_cap_mint(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_chan_cap(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_chan_cap_visit, NULL);
}

/* A `send(ch, v)` whose channel element crosses BY REFERENCE — the region +
 * envelope form. It needs statements (create a region, deep-copy into it, wrap
 * both in a heap envelope), so unlike a scalar send it is not an expression:
 * the gate admits it only in statement position and lower_native_stmt's
 * EXPR_STMT arm lowers it. */
bool
node_is_chan_byref_send(const velo_ast_node_t *n)
{
    /* A request channel's ask and reply ship a value across exactly as a
     * send does — the region + envelope build, the
     * cgchan/proto-copy latches — keyed on THEIR payload's type
     * (chan_op_payload_type: the request element, or the reply). */
    if ((!chan_call_named(n, "send", 4) && !node_is_chan_ask(n) &&
         !node_is_chan_reply(n)) ||
        (n->items.count != 2 && !node_is_chan_ask(n))) {
        return false;
    }
    const velo_ast_node_t *chn = n->items.items[0];
    return ctype_of(chn) == CT_CHAN &&
           chan_payload_rides_envelope(ctype_of_type(chan_op_payload_type(n)));
}

/* True if @p node's subtree contains a by-reference channel send. */
static velo_ast_visit_t
node_has_byref_chan_send_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node_is_chan_byref_send(node)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_byref_chan_send(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_byref_chan_send_visit, NULL);
}

/* True if @p node's subtree contains an async construct: `sleep` (a timer
 * park), `with Domain()` (a nursery scope), `spawn`, `await`, `select`, a
 * blocking socket
 * op (accept / sock_recv park on the fd), a `tls` bespoke park op, or a
 * channel op (send / recv — a task that uses a channel is concurrent, and recv
 * parks). Such a construct forces the enclosing task to lower to a Velo
 * state-machine run_fn (with park points) rather than a plain run-to-completion
 * function. @p count_send and @p count_close include the bare `send` / `close`
 * terms — SEPARATE flags, because the two differ exactly where it matters: a
 * send can park (when the channel is bounded and full) while a close never
 * can. A DEFER body is walked with @p count_close false and @p in_defer
 * true: a deferred close, a reply, and a send the checker admits there (one
 * in an unbounded program) are plain code at each exit edge, never a park
 * position. See the two wrappers below for who passes what.
 *
 * Takes @p cg / @p mod so the `tls`
 * arm can resolve the AUTHORITATIVE tls_park_kind_of instead of a bare-name
 * test — both are available at every one of this walk's callers
 * (node_has_async's three call sites and node_has_sync_unlowerable_async's
 * one, which derives @p mod from the enclosing task's own mod_id, same as
 * task_is_async_eff does for the same reason: asyncness is a property of the
 * task, not of any viewing module). A bare-name false positive here declined
 * a whole program outright, not merely over-classified it: a plain user task
 * named e.g. `read_tls`, called from inside a Domain body that also does
 * genuine async work, made node_has_async(_or_call) see a park where there was
 * none and refuse native compilation for the enclosing task, while the VM ran
 * the identical program (see this file's own tls_park_kind_of doc). */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    bool count_send;
    bool count_close;
    bool in_defer;
    bool skip_reply; /* a reply is not counted (str_render_reply_only) */
} node_has_async_impl_q_t;

static velo_ast_visit_t
node_has_async_impl_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((node_has_async_impl_q_t *)ctx)->cg;
    uint16_t mod = ((node_has_async_impl_q_t *)ctx)->mod;
    bool count_send = ((node_has_async_impl_q_t *)ctx)->count_send;
    bool count_close = ((node_has_async_impl_q_t *)ctx)->count_close;
    bool in_defer = ((node_has_async_impl_q_t *)ctx)->in_defer;
    /* A defer body cannot wait (the checker's rule): the close, reply or
     * unbounded send it may hold never parks, and the exit plan emits it as
     * plain code at each exit edge, so the DEFER statement is no park
     * position of its own. */
    if (node->kind == VELO_AST_DEFER && count_close) {
        node_has_async_impl_q_t in = *(node_has_async_impl_q_t *)ctx;
        in.count_close = false;
        in.in_defer = true;
        return velo_ast_visit(node->b, node_has_async_impl_visit, &in)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    if (node->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its body runs at a call, elsewhere */
    }
    if (node->kind == VELO_AST_SLEEP || node->kind == VELO_AST_WITH ||
        node->kind == VELO_AST_SPAWN || node->kind == VELO_AST_AWAIT ||
        /* a select PARKS; until a futureless (`readable`-only)
         * select could stand outside a Domain, the enclosing WITH always
         * answered first. */
        node->kind == VELO_AST_SELECT || node_is_socket_park(node) ||
        /* `for x in ch` parks at its loop head each pass. */
        node_is_chan_for(node) ||
        tls_park_kind_of(cg, mod, node) != VELO_NAT_PARK_NONE ||
        /* a send parks only under the chan-cap latch, which is also what
         * makes the checker refuse one in a defer body */
        (count_send && (!in_defer || cg->native_has_chan_cap) &&
         chan_call_named(node, "send", 4)) ||
        (count_close && node_is_chan_close(node)) || node_is_chan_recv(node) ||
        /* A reply never parks, but it reads the TASK's owed replies, so
         * a body holding one lowers as a task state machine (velo__t in
         * scope) on every axis — unlike close, which a sync body can
         * lower through its threaded chan pool. A deferred reply is
         * skipped only by node_has_async (in_defer); the task-level
         * classification (count_close false) still counts it. */
        (!in_defer && !((node_has_async_impl_q_t *)ctx)->skip_reply &&
         node_is_chan_reply(node)) ||
        node_is_served_op(node) ||
        (cg->native_has_pipe &&
         (node_is_pipe_io(cg, mod, node) || node_is_file_for(node))) ||
        cg_file_site(cg, node)) {
        return VELO_AST_VISIT_STOP;
    }
    /* A `coop while`/`coop for` cooperatively yields mid-loop, so it drives the
     * task to the state-machine lowering (the async run_fn), exactly like a
     * park. */
    if ((node->kind == VELO_AST_WHILE || node->kind == VELO_AST_FOR) &&
        node->flag) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_async_impl(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node,
                    bool count_send, bool count_close)
{
    node_has_async_impl_q_t q = {cg,          mod,   count_send,
                                 count_close, false, false};
    return velo_ast_visit(node, node_has_async_impl_visit, &q);
}

/* @ref node_has_async_but_reply (codegen_classify_internal.h). */
bool
node_has_async_but_reply(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *node)
{
    node_has_async_impl_q_t q = {cg,    mod,   cg->native_has_chan_cap,
                                 false, false, true};
    return velo_ast_visit(node, node_has_async_impl_visit, &q);
}

bool
node_has_async(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node)
{
    return node_has_async_impl(cg, mod, node, /*count_send=*/true,
                               /*count_close=*/true);
}

/* The async constructs a body must NOT contain to lower through the SYNC
 * emitter (a plain C function — no state machine, so nothing in it can park).
 * The method containment keys on THIS, so a send-only method
 * stays native while a parking one declines. One copy: all wrappers share
 * node_has_async_impl.
 *
 * The bare-SEND term is LATCH-DEPENDENT, which is the whole subtlety. In an
 * unbounded program a send is a plain buffered call (velo_chan_send_raw never
 * blocks), so a send-only body needs no state machine. Under the chan-cap
 * latch it IS a park point — stmt_is_bounded_send_park makes EVERY send one,
 * program-wide — and a sync function cannot park. Keying this on
 * node_has_async_impl(false) unconditionally is what let a bounded program's
 * send-only METHOD lower to the raw, cap-ignoring send: a Chan(1) buffer grew
 * without bound and the program diverged from the VM (which parks the sender
 * forever).
 *
 * Only the SEND term moves with the latch. `close` is excluded unconditionally
 * — velo_chan_close just decrements the endpoint count and fulfils a parked
 * receiver's future, so it never parks whatever the channel's bound is
 * (stmt_is_bounded_send_park matches `send` alone). Riding close on the same
 * flag declined a bounded program's close-in-a-method, which lowers correctly.
 * */
static bool
node_has_sync_unlowerable_async(const cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *node)
{
    return node_has_async_impl(cg, mod, node,
                               /*count_send=*/cg->native_has_chan_cap,
                               /*count_close=*/false);
}

/* True if @p task is async — its body drives suspension / structured
 * concurrency, so the native backend lowers it to a state-machine task. A
 * SEND-only body is not: in an unbounded program the sync emitter lowers a
 * send to the never-blocking velo_chan_send_raw, so such a task stays a plain
 * callable C function (which is what makes `push(ch, v)` an ordinary call).
 * Under the chan-cap latch a send parks, so the send exemption
 * lapses; node_has_sync_unlowerable_async holds that one rule for both this
 * and the method gate. Being SPAWNED separately forces the state-machine
 * lowering — see task_needs_async_lowering, which is what a call site must
 * consult. */
bool
task_is_async(const cg_t *cg, const velo_ast_node_t *task)
{
    /* task->mod_id, not a passed-in mod: same reason task_is_async_eff below
     * ignores its own mod parameter and resolves from decl->mod_id instead —
     * asyncness is a property of the TASK, not of any viewing module. */
    return task->b != NULL &&
           node_has_sync_unlowerable_async(cg, task->mod_id, task->b);
}

/* Index of @p d in the graph's decl table, or -1. Linear — the table is a
 * program's worth of declarations, and each query was a whole-program WALK
 * before. */
int
spawn_graph_index(const cg_spawn_graph_t *g, const velo_ast_node_t *d)
{
    if (d == NULL) {
        return -1;
    }
    for (size_t i = 0; i < g->count; i++) {
        if (g->decls[i] == d) {
            return (int)i;
        }
    }
    return -1;
}

/* Whole-program call-graph reachability: is @p task async EFFECTIVELY —
 * syntactically (task_is_async), or by a CALL that reaches an effectively-
 * async task (the sync-call-to-async ruling: the caller transitively parks
 * through the call, so it lowers as a state machine too)? An O(1) bitmap
 * read of cg->spawn_graph's async_eff closure (cg_async_eff_build) — never a
 * per-query walk, so it terminates on a call-graph cycle by construction
 * (the closure visits each declaration once, full stop) and never runs out
 * of anything to give an acyclic chain of any length (see this
 * function's own doc in codegen_classify_internal.h for what a depth BUDGET
 * cost here). The resolution needs cg+mod, so this cannot live in the pure
 * node_has_async family. */
bool
task_is_async_eff(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    (void)mod; /* kept for signature stability; see below */
    /* A body-less decl (a signature-only protocol method, a body-less
     * `@extern`) can never park -- cg_async_eff_build's own scan already
     * guarantees this bitmap-side (task_is_async requires task->b != NULL,
     * and async_reach_scan never runs for a NULL body, so such a decl
     * carries no outgoing edge for the closure to mark it through) -- but
     * that invariant is not visible AT THIS CALL SITE without saying it:
     * a caller that dereferences task->b right after (e.g.
     * task_inst_is_native_impl's per-statement walk, gated on `async_eff`
     * alone) has nothing left to prove it non-NULL. Said explicitly rather
     * than left implicit in the closure's own construction. */
    if (task->b == NULL) {
        return false;
    }
    const cg_spawn_graph_t *g = cg->spawn_graph;
    assert(g != NULL && "spawn graph read before it was built");
    /* Effective asyncness is a property of the TASK, not of any viewing
     * module: resolution runs from the task's OWN registration in the graph
     * (keyed by pointer identity, never by name), or a module-private call
     * graph (helper -> slow, both in modx) would read as non-async from the
     * outside (the helper would then lower sync and call a nonexistent
     * symbol). */
    int idx = spawn_graph_index(g, task);
    if (idx >= 0) {
        return g->async_eff[(size_t)idx] != 0;
    }
    /* Every TASK_DECL and every struct/enum method is registered by
     * cg_spawn_graph_build's Pass 1 — the same domain callee_async_target_decl
     * and proto_dispatch_impls ever resolve into, so a miss here is not
     * expected to fire on any admitted program. Fall back to the syntactic-
     * only check rather than an out-of-bounds read: it cannot see a call this
     * decl makes, but it is the one answer that stays SAFE (never claims
     * "sync" for a task whose own body directly parks). */
    assert(false && "task/method not registered in the spawn graph");
    return task_is_async(cg, task);
}

typedef struct {
    const cg_t *cg;
    uint16_t mod;
} node_has_async_call_q_t;

static velo_ast_visit_t
node_has_async_call_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((node_has_async_call_q_t *)ctx)->cg;
    uint16_t mod = ((node_has_async_call_q_t *)ctx)->mod;
    if (n->kind == VELO_AST_SPAWN) {
        /* A SPAWNED call is not a SYNC call: the spawn machinery owns it.
         * Descending into the spawn's call node made the WITH-body root-only
         * net reject every ordinary `f = spawn child() inside d` (re-review
         * fix fallout, caught by three pre-existing parity cases). */
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        /* Making a function value runs nothing; a call through it is the
         * call's own arm (node_is_fnval_async_call). */
        return VELO_AST_VISIT_SKIP;
    }
    if (n->kind == VELO_AST_CALL) {
        /* Task or METHOD — the family's shared resolver. A sync body calling
         * an async method must classify exactly as one calling an async task:
         * the plain call path would otherwise emit the sync symbol, which for
         * an async method does not exist. */
        const velo_ast_node_t *decl = callee_async_target_decl(cg, mod, n);
        if (decl != NULL && decl->b != NULL &&
            task_is_async_eff(cg, decl->mod_id, decl)) {
            return VELO_AST_VISIT_STOP;
        }
        /* A runtime="complex" extern call is a PARK POINT (S7b): the
         * caller dispatches and awaits, so it lowers as a state machine
         * exactly as if it called an async task — the axis term the
         * scheduler-scale design named. */
        if (node_is_complex_extern_call(cg, mod, n)) {
            return VELO_AST_VISIT_STOP;
        }
        /* A PROTOCOL-dispatched call into a parking implementation
         * is a PARK POINT for the identical reason: the caller spawns
         * the tag-chosen child and awaits it. callee_async_target_decl
         * (codegen.c) cannot see it — it resolves no static owner for a
         * protocol receiver, by design — so without this arm the task holding
         * such a call classified as SYNC and lowered a plain call to the
         * dispatch thunk. */
        if (node_is_proto_async_dispatch(cg, mod, n) ||
            node_is_fnval_async_call(cg, n)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_async_call(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    node_has_async_call_q_t q = {cg, mod};
    return velo_ast_visit(n, node_has_async_call_visit, &q);
}

/* Does @p n hold ANY park source a native statement walker must thread — a
 * SYNTACTIC async construct (await/spawn/sleep/recv/…: node_has_async) OR a
 * sync call to an effectively-async callee (node_has_async_call, which the
 * syntactic walk cannot see — the call parks on the spawned child's
 * future)?
 *
 * THE ONE KEYING PREDICATE for every site that decides "does this
 * statement/branch/loop take the async lowering path" (CPLX-LOOP-ROOT): the
 * emit dispatches (the task-top walker's and emit_async_branch's
 * if/match/loop arms), the park-count loop arm, domain_branch_ok's
 * if/match/loop triggers, the buried-park belts, collect_resumable_loop_temps'
 * coop-for index minting and range_resumable_computed_stop's temp minting.
 * Before this existed those sites keyed on node_has_async alone, so a body
 * whose ONLY park source was an async-callee call gate-admitted but
 * SYNC-lowered — implicit-declaration broken C, measured in the fence-lift
 * probe. One spelling, no drift. */
bool
node_has_async_or_call(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    return node_has_async(cg, mod, n) || node_has_async_call(cg, mod, n);
}

/* Is @p n a CALL resolving to a runtime="complex" `@extern` (S7b)? THE
 * one spelling of the shape — the classifier, the shape predicate below,
 * the gate's admission and the emitter's branch all read this, so the
 * emission and the count family stay keyed on one predicate (the S2/S7a
 * discipline). */
bool
node_is_complex_extern_call(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_CALL) {
        return false;
    }
    const velo_ast_node_t *decl = callee_task_decl(cg, mod, n);
    velo_lang_meta_extern_t ext;
    return decl != NULL && decl->b == NULL &&
           velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
           ext.runtime == VELO_LANG_EXTERN_RT_COMPLEX;
}

/* A BARE `-> None` complex-extern call statement (GIR1: the mainloop
 * shape — g_main_loop_run was the named customer). ONE spelling for
 * every reader: the statement gate's admission, the async
 * classifiers (task-top and Domain-body), the synthetic-future
 * collection, and both emitters. The signature fence rides inside, so
 * an admitted statement is exactly one the wrapper emitter serves. */
bool
stmt_is_complex_none_call(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *st)
{
    if (st == NULL || st->kind != VELO_AST_EXPR_STMT || st->a == NULL ||
        !node_is_complex_extern_call(cg, mod, st->a)) {
        return false;
    }
    const velo_ast_node_t *decl = callee_task_decl(cg, mod, st->a);
    const velo_lang_extern_decl_plan_t *dp =
        decl != NULL ? cg_extplan(cg, decl) : NULL;
    return dp != NULL && dp->ret.kind == VELO_EXTERN_VOID &&
           complex_extern_signature_ok(cg, mod, decl);
}

/* The PROTOCOL slot declaration a method CALL names, or NULL when @p call is
 * not a dispatch through a protocol-typed receiver. The slot — not any
 * implementation — because it is the slot's name and ctypes that decide which
 * concrete bodies the dispatch can reach (struct_provides_slot), and because
 * callee_method_decl deliberately returns NULL for a protocol receiver (it
 * names no static owner). */
const velo_ast_node_t *
proto_dispatch_slot(const cg_t *cg, const velo_ast_node_t *call)
{
    (void)cg;
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL ||
        call->a->kind != VELO_AST_ATTR ||
        call->a->aux == VELO_AST_ATTR_MODULE_MEMBER) {
        return NULL;
    }
    const velo_ast_node_t *recv = call->a->a;
    if (recv == NULL || ctype_of(recv) != CT_PROTOCOL) {
        return NULL;
    }
    const velo_ast_node_t *proto = protocol_decl_of_type(recv->rtype);
    return proto == NULL ? NULL
                         : method_of(proto, call->a->text, call->a->text_len);
}

size_t
proto_dispatch_impls(const cg_t *cg, const velo_ast_node_t *call,
                     const velo_ast_node_t **sds, const velo_ast_node_t **mds,
                     size_t cap)
{
    const velo_ast_node_t *slot = proto_dispatch_slot(cg, call);
    if (slot == NULL) {
        return 0;
    }
    size_t n = 0;
    for (size_t si = 0; si < cg->prog->items.count; si++) {
        const velo_ast_node_t *sd = cg->prog->items.items[si];
        if (sd->kind != VELO_AST_STRUCT_DECL ||
            !struct_provides_slot(cg, sd, slot)) {
            continue;
        }
        const velo_ast_node_t *md = method_of(sd, slot->text, slot->text_len);
        if (md == NULL) {
            continue; /* unreachable: struct_provides_slot found it */
        }
        if (n < cap) {
            sds[n] = sd;
            mds[n] = md;
        }
        n++;
    }
    return n;
}

/* No call-graph depth BUDGET is threaded here. A struct that implements a
 * protocol and dispatches through that SAME protocol inside its implementing
 * method (a composite / decorator — `http`'s `Router.handle` calling
 * `r.h.handle(req)` over a `List[Route]` whose `h` is a `Handler`) is one of
 * the dispatch's own implementations, so a budget that reset on each hop
 * would never terminate, and one that ran out must not classify the
 * enclosing task SYNC (the sync emitter would call a symbol that exists only
 * as `_run`).
 *
 * task_is_async_eff reads an O(1) whole-program reachability closure
 * (cg_async_eff_build): every impl's async-effectiveness is the SAME answer
 * regardless of who asks, and the closure itself is what stops a
 * self-dispatching composite from looping (each declaration is visited once,
 * globally, when the graph is built — see cg_async_eff_build's own doc).
 * `native_protocol_composite_self_dispatch` pins the composite shape. */
bool
node_is_proto_async_dispatch(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *n)
{
    (void)mod; /* effective asyncness is a property of the IMPLEMENTATION's own
                * module, exactly as task_is_async_eff's doc argues */
    const velo_ast_node_t *sds[VELO_CG_MAX_PROTO_IMPLS];
    const velo_ast_node_t *mds[VELO_CG_MAX_PROTO_IMPLS];
    size_t count =
        proto_dispatch_impls(cg, n, sds, mds, VELO_CG_MAX_PROTO_IMPLS);
    size_t seen =
        count < VELO_CG_MAX_PROTO_IMPLS ? count : VELO_CG_MAX_PROTO_IMPLS;
    for (size_t i = 0; i < seen; i++) {
        if (mds[i]->b != NULL &&
            task_is_async_eff(cg, sds[i]->mod_id, mds[i])) {
            return true;
        }
    }
    /* An OVER-CAP dispatch whose first @c VELO_CG_MAX_PROTO_IMPLS pairs are
     * all SYNC reports the plain shape, and that is deliberate rather than a
     * truncation bug: the plain thunk switches on the tag with no bound at
     * all, so an all-sync protocol with more implementations than this cap
     * still lowers exactly as before. An async
     * implementation hiding past the cap sends the call down the plain path
     * too — where protocol_dispatch_ok (which walks EVERY satisfying struct,
     * uncapped) declines it by name. The cap therefore costs no admitted
     * program its lowering; it only bounds the async SWITCH, and
     * proto_async_dispatch_ok refuses an over-cap count there. */
    return false;
}

/* The SHAPE test the gate arms key on (mirroring node_is_socket_park's
 * usage): a user-task CALL whose resolved callee is effectively async. Shape
 * only — call_to_async_ok (codegen_classify_call.c) judges admissibility. */
bool
node_is_async_user_call(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_CALL) {
        return false;
    }
    /* A complex-extern call IS the async-user-call shape (S7b): it rides
     * the whole sync-call-to-async pipeline — the synthetic future temp,
     * the await park, the count family — with only the SPAWN half
     * branched at the emission arms (dispatch instead of spawn). */
    if (node_is_complex_extern_call(cg, mod, n)) {
        return true;
    }
    /* A PROTOCOL-dispatched call into a parking implementation
     * IS the async-user-call shape too, for the same reason the complex-extern
     * arm above is: it rides the whole pipeline and branches only at the spawn
     * half, where the receiver's tag chooses which concrete child to mint. */
    if (node_is_proto_async_dispatch(cg, mod, n)) {
        return true;
    }
    /* A call through a function value some value of whose type waits: the
     * record's spawn entry chooses the child (fnval_call_arms). */
    if (node_is_fnval_async_call(cg, n)) {
        return true;
    }
    const velo_ast_node_t *decl = callee_async_target_decl(cg, mod, n);
    return decl != NULL && decl->b != NULL && task_is_async_eff(cg, mod, decl);
}
