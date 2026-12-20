/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_top.c
 * @brief C backend, async lowering: the task-top bind and hoist emitters.
 *
 * The emitters emit_native_async_run hands a top-level park statement to: a
 * socket park bind, a complex @extern call, a hoisted discard, an async call
 * bind, the try-propagation park tail, bind, discard and hoist, a recv bind and
 * the return substitution, with the socket-park and tls-wait predicates they
 * read. The run_fn itself is codegen_async_run.c; the seam is
 * codegen_async_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/native.h"

/* True if @p call resolves (through the declaration) to a `tls` operation
 * that actually WAITS -- the narrower twin of tls_park_kind_of, used where
 * cg/mod are available. */
static bool
node_is_tls_wait_park_of(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *call)
{
    return velo_nat_park_is_tls_wait(tls_park_kind_of(cg, mod, call));
}

/* True if @p node's subtree contains an accept/sock_recv socket-park binding —
 * anywhere, INCLUDING inside control flow. Drives the run_fn's IO_WAITER flag +
 * io manifest, which the runtime's io_check_manifest asserts on: a socket-park
 * nested in an if must still declare the task an IO waiter.
 *
 * Takes cg/mod rather than reading a SYNTACTIC bare-name test, because a
 * bare-name
 * false positive here is NOT the harmless over-declaration it looks like: it
 * was measured producing a `.io = {{"socket", VELO_IO_READ | VELO_IO_WRITE}}`
 * manifest with NO corresponding `#include "velo/io.h"`, since the SEPARATE
 * program_has_sockets/node_has_sockets gate that decides the include has no
 * reason to fire for a program with no real Socket and no genuine `tls` call
 * -- `VELO_IO_READ`/`VELO_IO_WRITE` undeclared, a hard compile failure, not a
 * benign extra bit. callee_task_decl's `resolved_decl` fast path means the
 * resolved form costs a genuine caller nothing extra: no walker in this file
 * cheap-rejects a `tls` call by name before resolving its declaration. */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
} node_has_socket_park_q_t;

static velo_ast_visit_t
node_has_socket_park_visit(const velo_ast_node_t *node, void *ctx)
{
    const cg_t *cg = ((node_has_socket_park_q_t *)ctx)->cg;
    uint16_t mod = ((node_has_socket_park_q_t *)ctx)->mod;
    if (node->kind == VELO_AST_EXPR_STMT || node->kind == VELO_AST_LET ||
        node->kind == VELO_AST_ASSIGN) {
        const velo_ast_node_t *oc = stmt_offload_call(cg, node);
        if (oc != NULL ? call_offload_ops(oc)->waits_readable
                       : stmt_is_io_park(cg, mod, node)) {
            /* An offload row that may wait on its descriptor
             * (emit_async_offload_park) is an fd park too. */
            return VELO_AST_VISIT_STOP;
        }
    }
    if (cg_file_for_parks(cg, node)) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_READABLE) {
        /* a select's `readable` arm parks on its handle's fd
         * (lower_native_select's VELO_TASK_IO_WAIT_RECEIVE), so the task is
         * an fd waiter with a READ manifest like any socket park. */
        return VELO_AST_VISIT_STOP;
    }
    if ((node->kind == VELO_AST_LET || node->kind == VELO_AST_ASSIGN) &&
        (node_is_socket_park(node->b) ||
         node_is_tls_wait_park_of(cg, mod, node->b))) {
        /* node_is_tls_wait_park_of -- the WAIT question, not merely a park
         * POSITION: this drives the
         * IO_WAITER flag and the io manifest the runtime asserts on, so the
         * question here really is "does this wait on a descriptor" --
         * `accept_tls`/`connect_tls` are park POSITIONS but never wait, and
         * declaring a task an fd waiter that never waits is a claim nothing
         * should have to trust. */
        return VELO_AST_VISIT_STOP;
    }
    if (velo_nat_park_is_tls_wait(match_subject_park_kind(cg, mod, node))) {
        /* a `match <tls op>(...)` SUBJECT is a park position too —
         * the hoist lowers it through the very same emit_async_tls_park that
         * emits the `return VELO_TASK_IO_WAIT` this flag and manifest exist to
         * declare. Without this arm the generic recursion below walks into the
         * subject and finds only a CALL, not a LET/ASSIGN, so the task waited
         * on an fd it never declared. Same node_is_tls_WAIT_park_of the
         * binding arm uses, for the same reason: accept_tls/connect_tls are
         * park POSITIONS that never touch a descriptor. */
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_TRYPROP && node->a != NULL &&
        (node_is_socket_park(node->a) ||
         node_is_tls_wait_park_of(cg, mod, node->a))) {
        /* a fallible park builtin under a whole-statement `!`
         * (`return sock_read(c, n)!`, `d = accept(l, timeout=t)!`, `if
         * read_tls(...)!:`) is hoisted through the very same _park_into
         * emitters — it WAITS on the fd, so it must be declared here or the
         * runtime's io-manifest assert fires the first time it really parks
         * (review-measured: native abort 134 vs VM 1). Same wait/never-wait
         * split as the arms above. */
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_MATCH && node_is_socket_park(node->a)) {
        /* the socket-park twin of the `tls` arm just above —
         * `match accept(l):` / `match sock_recv(c):` / `match sock_read(c,
         * n):` hoist the SUBJECT through emit_async_socket_accept_timeout_
         * park_into / emit_async_socket_park_into /
         * emit_async_socket_read_park_into, the very emitters that emit
         * `VELO_TASK_IO_WAIT(_TIMEOUT)`. Every one of node_is_socket_park's
         * three members genuinely waits on the fd (unlike accept_tls/
         * connect_tls above, there is no non-waiting member to exclude), so
         * this arm is unconditional wherever node_is_socket_park itself is
         * true — no wait/never-wait split needed. Without this arm the
         * generic recursion below walks into the subject and finds only a
         * CALL, not a LET/ASSIGN, exactly the gap this mirrors. */
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_socket_park(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node)
{
    node_has_socket_park_q_t q = {cg, mod};
    return velo_ast_visit(node, node_has_socket_park_visit, &q);
}

/* the task body's TOP-LEVEL statement arms, one helper
 * per arm the old if-chain in emit_native_async_run carried, each guarded by
 * that arm's own condition (an emitter returns whether it took the
 * statement). The walk itself now switches over classify_async_stmt, the
 * classification the five nested walkers read (cg_stmt_shape_t's doc,
 * codegen_gate_internal.h), and calls from each `case` exactly the arms a
 * statement of that shape can reach. The gate's
 * half of the same switch is task_top_stmt_admits (codegen_native.c). */

/* `x = accept(s)` / a socket read / a TIMED accept / a sock_write / a
 * `tls` operation, bound at the task's top level (stmt_is_socket_park_bind). */
bool
emit_top_socket_park_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *st, const local_set_t *all,
                          int *state)
{
    if (!stmt_is_socket_park_bind(cg, mod, st)) {
        return false;
    }
    /* TLS first: a renamed `tls` row under a plain socket-op name is a TLS
     * park. */
    if (tls_park_kind_of(cg, mod, socket_park_bind_call(st)) !=
        VELO_NAT_PARK_NONE) {
        emit_async_tls_park(cg, fn, mod, task, st, all, state);
    } else {
        emit_async_socket_park_any(cg, fn, mod, task, st, all, state);
    }
    return true;
}

/* GIR1: the bare `-> None` complex call at the task's top level -- dispatch
 * + park + DISCARD (nothing to bind by typing). Guard first, like every
 * dispatch site. */
bool
emit_top_complex_none_call(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state)
{
    if (!stmt_is_complex_none_call(cg, mod, st)) {
        return false;
    }
    const velo_ast_node_t *callee = st->a->a;
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    int m = inline_spawn_future_name(callee->text, callee->text_len, ftmp,
                                     sizeof ftmp);
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    emit_extern_predispatch_deadline_guard(cg, fn, task, mod, st->a);
    emit_async_complex_dispatch(cg, fn, mod, st->a, fdup, (uint32_t)m);
    emit_async_await_park_discard(cg, fn, mod, task, fdup, (uint32_t)m, all,
                                  state, st->a);
    return true;
}

/* a bare `f(...)` statement -- the whole result discarded --
 * calling a PARKING velo task at the task's OWN top level: the implicit-owner
 * shape (task_has_async_call_root, via hoisted_async_call_ok) rides this
 * task's own nursery. */
bool
emit_top_hoisted_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task, const velo_ast_node_t *st,
                         const local_set_t *all, int *state)
{
    if (st->kind != VELO_AST_EXPR_STMT || !hoisted_async_call_ok(cg, mod, st)) {
        return false;
    }
    emit_async_discard_call(cg, fn, mod, task, st, all, state);
    return true;
}

/* `v = slow(7)` -- the sync-call-to-async root: spawn the callee into the
 * synthetic future temp (the inline await-spawn's naming), then park on it
 * into the binding. The gate (call_to_async_ok) admitted the shape. */
bool
emit_top_async_call_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task, const velo_ast_node_t *st,
                         const local_set_t *all, int *state)
{
    if ((st->kind != VELO_AST_LET && st->kind != VELO_AST_ASSIGN) ||
        !node_is_async_user_call(cg, mod, st->b)) {
        return false;
    }
    const char *nm = st->kind == VELO_AST_LET ? st->text : st->a->text;
    uint32_t nl = st->kind == VELO_AST_LET ? st->text_len : st->a->text_len;
    if (node_is_fnval_async_call(cg, st->b)) {
        emit_async_fnval_call_bind(cg, fn, mod, task, st, nm, nl, st->b, all,
                                   state);
        return true;
    }
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    if (node_is_complex_extern_call(cg, mod, st->b)) {
        /* The S7b branch: DISPATCH instead of spawn; the park half is shared
         * unchanged. The guard first -- same review Blocker as the
         * Domain-body site. */
        emit_extern_predispatch_deadline_guard(cg, fn, task, mod, st->b);
        emit_async_complex_dispatch(cg, fn, mod, st->b, fdup, (uint32_t)m);
    } else {
        cx_push(
            cg, fn,
            lower_native_async_call_root(cg, mod, st->b, fdup, (uint32_t)m));
    }
    emit_async_call_park_bind(cg, fn, mod, task, st, nm, nl, st->b, fdup,
                              (uint32_t)m, all, state);
    return true;
}

/* The shared tail of the two task-top `!` arms below: the
 * spawn/dispatch of @p call into @p fdup, the park into the hidden UNION
 * temp @p eudup, then propagate-or-bind. The ERROR-exit defers run INSIDE the
 * propagate arm, after the rewrap and before the exit (the Domain arm's
 * order). They are not emitted BEFORE this `if`: they would run on the
 * SUCCESS edge too (a plain defer body twice -- here and at the task's own
 * end -- and an errdefer on a path that did not fail): a native/VM
 * divergence, and in the HTTP client a double free. @p prop is the TRYPROP
 * node the exit plan keys the error exit on. */
static void
emit_top_tryprop_park_tail(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st,
                           const velo_ast_node_t *prop, const char *fdup,
                           uint32_t m, const char *eudup, uint32_t em,
                           const local_set_t *all, int *state)
{
    const velo_ast_node_t *call = prop->a;
    if (node_is_complex_extern_call(cg, mod, call)) {
        emit_extern_predispatch_deadline_guard(cg, fn, task, mod, call);
        emit_async_complex_dispatch(cg, fn, mod, call, fdup, m);
    } else {
        cx_push(cg, fn, lower_native_async_call_root(cg, mod, call, fdup, m));
    }
    emit_async_await_park_named(
        cg, fn, mod, task, /*bind=*/NULL, eudup, em, fdup, m, all, state,
        node_is_complex_extern_call(cg, mod, call), call, CG_AWAIT_SYNC_CALL);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "if (%s.velo__is_err) {\n", eudup));
    cg->indent++;
    cx_push(cg, fn, lower_eu_rewrap_store_named(cg, mod, eudup, em));
    const velo_ast_node_t *rec = cg_exit_rec_enter(cg, prop);
    cx_push(cg, fn, lower_exit_defers(cg, mod, cg_plan_exit(cg, prop)));
    cg->exit_rec_key = rec;
    if (cg->in_native_main_task) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "goto velo__terminate;\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, lower_eu_ok_bind_named(cg, mod, st, eudup, em));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* `v: T = slow(7) !` / `v = slow(7) !`: the SAME
 * sync-call-to-async root as emit_top_async_call_bind -- spawn the callee,
 * park on it -- except the awaited value lands in the hidden UNION temp
 * (inline_tryprop_union_name), not directly in the binding: only the OK half
 * is `v`'s type, and the union must be inspected first. After the park
 * resumes, this is exactly the sync TRYPROP preamble's propagate-or-bind
 * (lower_eu_rewrap_store_named / lower_eu_ok_bind_named), reading the union
 * temp in place of a freshly-hoisted `velo__euK` -- the park already did the
 * hoist's job. The gate (call_to_async_ok, reached via
 * native_tryprop_root_ok's async-callee split) admitted the shape. */
bool
emit_top_tryprop_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const velo_ast_node_t *st,
                      const local_set_t *all, int *state)
{
    if ((st->kind != VELO_AST_LET && st->kind != VELO_AST_ASSIGN) ||
        st->b == NULL || st->b->kind != VELO_AST_TRYPROP ||
        !node_is_async_user_call(cg, mod, st->b->a)) {
        return false;
    }
    const char *nm = st->kind == VELO_AST_LET ? st->text : st->a->text;
    uint32_t nl = st->kind == VELO_AST_LET ? st->text_len : st->a->text_len;
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    char eutmp[CG_FOR_TEMP_NAME_MAX];
    int em = tryprop_root_union_temp(cg, mod, task->b, st, eutmp, sizeof eutmp);
    if (em <= 0) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "a `!` root's union temp cannot be named (too long, or more "
                "distinct union types for one name than CG_FRAME_MAX_IDENTS)");
        return true;
    }
    const char *eudup = cx_intern(cg, eutmp, (uint32_t)em);
    emit_top_tryprop_park_tail(cg, fn, mod, task, st, st->b, fdup, (uint32_t)m,
                               eudup, (uint32_t)em, all, state);
    return true;
}

/* `g() !`: the DISCARDED twin of emit_top_tryprop_bind -- spawn
 * the callee, park on it into the SAME kind of hidden union temp, then
 * propagate-or-bind, except the ok half has nowhere to go
 * (lower_eu_ok_bind_named's own st->kind dispatch discards it for an
 * EXPR_STMT, exactly as the sync bare-root preamble's
 * lower_eu_tryprop_ok_bind does -- codegen.c). Keyed on the CALL SITE plus
 * its occurrence within the task, not the callee's bare name -- see
 * inline_discard_call_key's doc: two
 * DIFFERENT declarations (a free task and a struct method) can share a
 * spelling, which would collide their hidden temps onto one struct field,
 * and a macro expansion can splice two such discards onto the IDENTICAL
 * (line, col). Matches emit_async_discard_call's sibling and every
 * collect-/count-family reader of this shape. */
bool
emit_top_tryprop_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task, const velo_ast_node_t *st,
                         const local_set_t *all, int *state)
{
    if (st->kind != VELO_AST_EXPR_STMT || st->a == NULL ||
        st->a->kind != VELO_AST_TRYPROP ||
        !node_is_async_user_call(cg, mod, st->a->a)) {
        return false;
    }
    const velo_ast_node_t *callee = st->a->a->a;
    char key[CG_FOR_TEMP_NAME_MAX];
    int km =
        inline_discard_call_key(cg, mod, task->b, callee, st, key, sizeof key);
    const char *nm = key;
    uint32_t nl = km > 0 ? (uint32_t)km : 0;
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    char eutmp[CG_FOR_TEMP_NAME_MAX];
    int em = inline_tryprop_union_name(nm, nl, eutmp, sizeof eutmp);
    const char *eudup = cx_intern(cg, eutmp, (uint32_t)em);
    emit_top_tryprop_park_tail(cg, fn, mod, task, st, st->a, fdup, (uint32_t)m,
                               eudup, (uint32_t)em, all, state);
    return true;
}

/* A STANDALONE recv at the task's top level -- the recv-LOOP arm handles the
 * looping form. */
bool
emit_top_recv_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                   const velo_ast_node_t *task, const velo_ast_node_t *st,
                   const local_set_t *all, int *state)
{
    if (!stmt_is_recv_bind(st)) {
        return false;
    }
    emit_async_recv_park(cg, fn, mod, task, /*cond=*/NULL, st, /*body=*/NULL,
                         all, state);
    return true;
}

/* a task-top `x = op(...)!` / `return op(...)!` / bare
 * `op(...)!` whose operand parks (the LET/ASSIGN/bare forms over a parking
 * velo task keep their own arms above): parked into a temp,
 * then the ordinary sync `!` lowering reads it. */
bool
emit_top_tryprop_hoist(cg_t *cg, cx_node_t *fn, uint16_t mod,
                       const velo_ast_node_t *task, const velo_ast_node_t *st,
                       const local_set_t *all, int *state)
{
    if (st->kind == VELO_AST_IF ||
        stmt_tryprop_park_prop(cg, mod, st) == NULL ||
        !emit_async_tryprop_hoist_open(cg, fn, mod, task, st, all, state)) {
        return false;
    }
    cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    emit_async_call_subst_close(cg);
    return true;
}

/* a top-level `return f(...)` over a parking task -- parked into
 * a temp, then the ordinary return. */
bool
emit_top_return_subst(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const velo_ast_node_t *st,
                      const local_set_t *all, int *state)
{
    if (st->kind != VELO_AST_RETURN ||
        !emit_async_call_subst_open(cg, fn, mod, task, st, all, state)) {
        return false;
    }
    cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    emit_async_call_subst_close(cg);
    return true;
}
