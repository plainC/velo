/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_classify_internal.h
 * @brief C backend seam: node and task classification (codegen_classify.c,
 * codegen_classify_call.c, codegen_classify_await.c).
 *
 * The AST classifiers and resolvers the gates and emitters interrogate:
 * await/park shapes, socket/TLS park kinds, protocol dispatch membership,
 * loop-temp names, crossing-requirement proofs. Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_CLASSIFY_INTERNAL_H
#define VELO_LANG_CODEGEN_CLASSIFY_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_bind.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/crossing.h" /* velo_lang_cross_req_t */
#include "velo/lang/mangle.h"   /* velo_mangle_for_temp_role_t */
#include "velo/lang/native.h"   /* velo_nat_park_t, velo_lang_offload_ops_t */

/* The most concrete implementations one protocol-dispatched method CALL can
 * reach at run time — the case arms `emit_native_dispatch_helpers`' thunk
 * writes, and the arms the async DISPATCH switch writes. A
 * dispatch with more than this many implementations declines rather than
 * silently emitting a truncated switch. */
#define VELO_CG_MAX_PROTO_IMPLS 32

/* The most arms one call through a function value that can wait dispatches
 * on (fnval_call_arms): the values of its type whose call waits. More
 * declines by name rather than truncate the switch. */
#define VELO_CG_MAX_FNVAL_ARMS 32

/* Defined in codegen_classify.c, codegen_classify_call.c and
 * codegen_classify_await.c. */

/* Decode `name = rhs` / bare-expression statements (LET / simple ASSIGN /
 * EXPR_STMT); false — with *rhs NULL — for any other shape. */
bool async_stmt_binding(const velo_ast_node_t *st, const char **name,
                        uint32_t *len, const velo_ast_node_t **rhs);
/* Decode a compound-assign await `target += await X` / `-=` (sets target IDENT
 * + the AWAIT node); false for any other shape. The await result lands in a
 * transient temp, then st->op applies — a use of the target, not a binding. */
bool compound_await_decode(const velo_ast_node_t *st,
                           const velo_ast_node_t **target,
                           const velo_ast_node_t **await_node);
bool stmt_await_expr_decode(const velo_ast_node_t *st);
/** The expression an expression-position await statement carries its awaits
 * in: an ASSIGN's right-hand side (never a root AWAIT / SPAWN, whose own
 * decoders claim them), a MATCH's subject or a statement-position print()
 * call; NULL for any other statement.
 * ONE copy of that choice. Readers: stmt_await_expr_decode,
 * node_max_expr_awaits_visit, native_block_park_count's CG_STMT_AWAIT_EXPR arm
 * (codegen_async.c), domain_await_expr_ok (codegen_gate_domain.c) and
 * emit_async_await_expr_stmt (codegen_async_await.c). */
const velo_ast_node_t *stmt_await_expr_of(const velo_ast_node_t *st);
/** Whether @p expr holds an AWAIT at any depth (NULL holds none). An await
 * lowers only through the substitution seam stmt_await_expr_decode's statements
 * arm, so a value outside those statements must not hold one. Readers:
 * stmt_await_expr_decode and domain_return_ok (codegen_gate_domain.c);
 * lower_native_expr's AWAIT arm is the loud belt behind them. */
bool expr_holds_await(const velo_ast_node_t *expr);
/** Whether @p naw awaits (node_collect_awaits' total) fit the persisted-slot
 * ceiling, VELO_CG_MAX_EXPR_AWAITS. Readers: domain_await_expr_ok, which
 * declines by name, and emit_async_await_expr_stmt, which re-asks as a belt. */
bool await_expr_count_ok(int naw);
/** Whether an expression-position AWAIT @p aw waits on a bare name, the only
 * future the transient machinery can park on. Readers: domain_await_expr_ok,
 * which declines by name, and emit_async_await_expr_stmt, which re-asks as a
 * belt. */
bool await_names_future(const velo_ast_node_t *aw);
/* Collect every AWAIT node under @p expr in LEFT-TO-RIGHT source order (the
 * VM's evaluation order, which the emitter's park order must match), up to
 * @p cap. Returns the total count — a return above cap means the caller
 * must refuse, not truncate. */
int node_collect_awaits(const velo_ast_node_t *expr,
                        const velo_ast_node_t **out, int cap);
/* Every AWAIT node is a hole (the multi-await widening reads each into its
 * own transient before the statement lowers), so insensitivity takes no
 * hole parameter any more. */
bool expr_park_order_insensitive(const velo_ast_node_t *node);
/* Persisted await slots this task needs: max(awaits - 1) over its
 * await-expression statements. ONE copy, read by the struct emitter (the
 * velo__xaw_slots member) and the run emitter (the stores/restores) — the
 * member-on-one-axis / writer-on-another drift is the recorded defect class. */
int task_expr_await_slots(const velo_ast_node_t *task);

/* Rewrite every parking call nested in an expression into a root-position
 * binding (codegen_park_hoist.c); needs cg->spawn_graph. Returns whether the
 * tree changed, and then the caller must re-check it before any gate runs. */
bool cg_park_hoist_apply(cg_t *cg);
/* The C name of a resumable for-loop's SYNTHETIC persisted temp
 * (`<loopvar>___I___<role>`): a K-role index (indexed coop-for) or a STOP-role
 * once-evaluated bound (computed-range coop/park-for). Minted from the loop-var
 * text via the unforgeable for-temp joint with NO cg, so
 * collect_resumable_loop_temps (struct field + persist + restore) and
 * emit_async_loop (the loop code) derive the identical, collision-free name.
 * Returns the length written (>= cap means truncated — unreachable here). */
int coop_for_temp_name(const velo_ast_node_t *fornode,
                       velo_mangle_for_temp_role_t role, char *out, size_t cap);
/* The K-role temp: an indexed coop-for's synthetic index. */
int coop_for_index_name(const velo_ast_node_t *fornode, char *out, size_t cap);
/* @p text (@p len bytes) clamped into @p buf (@p bufsz bytes) as the base of a
 * C temp: itself when it fits, else its head and a hash of the whole name (and
 * of each of @p salt), so two long names sharing a prefix stay distinct.
 * Returns the length written. Every temp named from a user name goes through
 * it. */
size_t cg_name_clamped_base(const char *text, size_t len, const uint32_t *salt,
                            size_t nsalt, char *buf, size_t bufsz);
/* The synthetic persisted future temp naming an INLINE `<name> = await (spawn X
 * inside d)`'s otherwise-nameless result future. Minted from the binding NAME
 * with NO cg, so collect_spawn_futures / collect_async_locals / the emitter
 * agree; the ___I___ joint is unforgeable, so no source name collides. Returns
 * the length written. */
int inline_spawn_future_name(const char *bind, uint32_t len, char *out,
                             size_t cap);
/* The synthetic persisted UNION temp for a sync-call-to-async TRYPROP root:
 * the "eu" sibling of inline_spawn_future_name's "fut", same
 * naming discipline (binding name + the unforgeable internal joint), no cg.
 * Returns the length written. */
int inline_tryprop_union_name(const char *bind, uint32_t len, char *out,
                              size_t cap);
/* The union temp of the binding `!` root @p root (a LET / ASSIGN whose rhs
 * is a TRYPROP over a sync call to an async task) in task body @p body:
 * inline_tryprop_union_name of its binding, suffixed with the
 * ordinal of the root's error-union C type among the DISTINCT ones the
 * task's `!` roots binding that same name have (walk order; none for the
 * first) -- a name bound by two such roots at two union types (a retype,
 * `v = f() !` an int then `v = g() !` a str) gets one correctly-typed temp
 * per type, where one temp typed by the first root emitted an assignment C
 * refuses. The ONE spelling collect_tryprop_root_eu_temps (the frame
 * field), tryprop_root_union_type (its type) and the run emitter share.
 * Returns the length written, or -1 when it does not fit. */
int tryprop_root_union_temp(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *body,
                            const velo_ast_node_t *root, char *out, size_t cap);
/* The call-site key for a DISCARDED async call's hidden temp(s): a macro
 * expansion stamps its whole cloned subtree to ONE position, so line/col
 * alone still collides two discards spliced from the SAME expansion. Feed the
 * result into
 * inline_spawn_future_name / inline_tryprop_union_name as the "bind" in
 * place of the callee's bare name wherever there is no binding to key on.
 * @p body is the ENCLOSING TASK's (or generator's) `->b` — every caller
 * already has it in hand — and @p cg / @p mod are threaded through to the
 * (line, col)-sharing occurrence walk. See the definition
 * (codegen_classify_await.c) for why the callee name alone is not enough, why
 * (line, col) alone still is not, and why the occurrence ordinal is re-derived
 * fresh per call rather than threaded as shared state. Returns the length
 * written. */
int inline_discard_call_key(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *body,
                            const velo_ast_node_t *callee,
                            const velo_ast_node_t *site, char *out, size_t cap);
/* The COMPUTED stop bound of a resumable range `for` (coop/park — those
 * emit_async_loop lowers), or NULL for a literal/bare-name bound. A computed
 * bound is evaluated ONCE into a persisted STOP-role temp (matching the VM's
 * once-materialised range); an int/name bound stays inline (re-read). The
 * SINGLE source of truth binding the one collector that mints the temp field
 * — collect_resumable_loop_temps (codegen_async.c, async tasks only, so a
 * SYNC task never declares an unused C local) — and
 * emit_async_loop (which fills + reads it). */
const velo_ast_node_t *
range_resumable_computed_stop(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *fornode);
/* The step of a resumable range `for` (those emit_async_loop lowers) whose
 * sign only the run knows (range_step_literal_sign 0), or NULL for a literal
 * step. Such a step is evaluated ONCE into a persisted STEP-role temp and
 * checked for zero there; read by collect_resumable_loop_temps (mints the
 * temp) and emit_async_loop (fills and reads it). */
const velo_ast_node_t *
range_resumable_computed_step(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *fornode);
void for_temp_base(const cg_t *cg, const velo_ast_node_t *fornode, char *buf,
                   size_t bufsz);
bool node_has_chan_cap(const velo_ast_node_t *n);
bool node_is_socket_park(const velo_ast_node_t *n);
bool node_is_sock_read_call(const velo_ast_node_t *n);
bool node_is_sock_write_call(const velo_ast_node_t *n);
bool node_is_sock_send_call(const velo_ast_node_t *n);
bool node_is_accept_call(const velo_ast_node_t *n);
bool node_is_connect_call(const velo_ast_node_t *n);
const velo_ast_node_t *connect_port_arg(const velo_ast_node_t *n);
const velo_ast_node_t *connect_timeout_kwarg(const velo_ast_node_t *n);
/* The `tls` bespoke operations. Both forms
 * resolve the callee's DECLARATION and read its registry row -- never a bare
 * callee NAME, which a `@native[module="tls", name=...]` declaration can
 * rebind to any task name. tls_park_kind_of takes `cg`/`mod` (every ordinary
 * reader); tls_park_kind_of_resolved is the cg/mod-LESS twin for a walker
 * with no module id in scope, reading the checker's own `resolved_decl` stamp
 * directly. codegen_classify.c carries the full argument. */
velo_nat_park_t tls_park_kind_of(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *call);
velo_nat_park_t tls_park_kind_of_resolved(const velo_ast_node_t *call);
/* A `match` whose SUBJECT is a parking `tls` operation -- the ONE
 * copy of that shape test, read by both match gates, the park-count walk, the
 * io-manifest walk and the subject emitter. codegen_classify.c's definition
 * names every reader and why they must agree. */
velo_nat_park_t match_subject_park_kind(const cg_t *cg, uint16_t mod,
                                        const velo_ast_node_t *match);
/* A HOISTED sync call to a PARKING velo task: a `match` SUBJECT (`match
 * read_request_tls(c):`) or a bare discarded EXPR_STMT (*
 * `write_response_tls(c, route(m, req))`) -- the two statement positions with
 * no plain C symbol to call and a park walker able to host one. ONE copy of the
 * shape test, read by both match gates, the EXPR_STMT gate arm, the Domain-body
 * gate, the owner-shape predicate, the synthetic-future collection, the
 * park-count walk and both hoisted-call emitters. codegen_classify.c's
 * definition names every reader, and the shapes it refuses structurally. @p st
 * is the MATCH or the EXPR_STMT node itself (its own
 * `->a` is the call in both cases). */
bool hoisted_async_call_ok(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *st);
bool socket_call_named(const velo_ast_node_t *n, const char *name,
                       uint32_t len);
const velo_ast_node_t *spawn_target_decl(const cg_t *cg, uint16_t mod,
                                         const velo_ast_node_t *spawn);

bool chan_call_named(const velo_ast_node_t *n, const char *name, uint32_t len);

/* Is @p sdecl an opaque @extern HANDLE (body-less `@extern struct`,
 * flag set)? THE one copy of the handle exemption — the sync-call-to-
 * async fences, the extern signature fences, and byref_copy_kind's
 * ARG_COPY_NONE arm all read it; the definition's doc (codegen_classify_call.c)
 * names every site and the 8-vs-16-byte fulfil/read contract. */
bool struct_is_extern_handle(const velo_ast_node_t *sdecl);

/* Does @p n hold ANY park source a native statement walker must thread —
 * a syntactic async construct OR a sync call to an effectively-async
 * callee? THE keying predicate for every async-path dispatch/count/gate
 * trigger (CPLX-LOOP-ROOT); the definition's doc (codegen_classify.c) names the
 * sites and the sync-lowered-broken-C class it closes. */
bool node_has_async_or_call(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n);
bool task_has_domain(const velo_ast_node_t *task);

/* The slot of @p task's implicit nursery: past every Domain's, so a Domain's
 * slot stays its nesting depth. */
int task_implicit_nursery_slot(const velo_ast_node_t *task);
/* The number of nursery slots @p task's struct carries: its Domain depth, plus
 * 1 for an IMPLICIT owner (a task with a parking call outside every Domain).
 * Zero for a non-owner. The ONE place the slot
 * count is decided — the struct member, every indexed reference and the
 * terminate sweep all read it, so they cannot disagree. */
int task_nursery_slots(const cg_t *cg, uint16_t mod,
                       const velo_ast_node_t *task);
bool task_is_async(const cg_t *cg, const velo_ast_node_t *task);
/* Takes cg/mod (review Should-fix follow-up) to resolve the `tls`
 * arm through the authoritative tls_park_kind_of rather than the bare-name
 * node_is_tls_park — the definition's doc (codegen_classify.c) has the full
 * argument. */
bool node_has_async(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node);
/** node_has_sync_unlowerable_async with a `reply` NOT counted: does @p node
 *  hold an async construct other than a reply (the question
 *  str_render_reply_only asks of a `__str__` body). Its send/close terms
 *  must track node_has_sync_unlowerable_async (codegen_classify.c). */
bool node_has_async_but_reply(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *node);
/* Effective asyncness — syntactic, or via a call-graph reachability closure
 * to an effectively async task (the sync-call-to-async ruling), OR a
 * PROTOCOL dispatch reaching one, OR a runtime="complex" `@extern` call.
 * O(1): a bitmap read of cg->spawn_graph's async_eff closure
 * (cg_async_eff_build, codegen_feature_spawn.c), computed ONCE over the whole
 * program by cg_spawn_graph_build — never a per-query, depth-bounded walk.
 *
 * THIS IS NOT DEPTH-BOUNDED (a bound spent one unit per call-graph hop was the
 * whole defect): an ENTRY-LEVEL check on a callee (a fresh budget) and the SAME
 * callee reached one hop into an enclosing task's OWN classification (a
 * budget one unit stingier, since reaching it already cost a hop) could
 * disagree about the identical question — the gate admitted a statement as
 * an async user call while the enclosing task classified itself SYNC, and
 * the sync emitter wrote a plain call to a symbol that exists only as
 * `_run`. Closing that required more than re-tuning the arithmetic: ANY
 * depth-bounded scheme where a fresh entry check and a nested one reach the
 * same node at different remaining budgets can disagree, because the
 * "budget" was standing in for a WHOLE-PROGRAM, context-INDEPENDENT fact
 * (whether a task can reach a park) that a per-query bound cannot represent
 * consistently. The reachability closure has no such context: every reader
 * gets the same answer regardless of how it got there, cycles terminate the
 * closure itself (each declaration visited once) rather than needing a
 * bound to survive one, and an acyclic chain of any length still resolves —
 * see cg_async_eff_build's own doc. */
bool task_is_async_eff(const cg_t *cg, uint16_t mod,
                       const velo_ast_node_t *task);
/* THE membership rule for a protocol dispatch, in one copy: fill @p sds /
 * @p mds with the (struct, method) pairs a protocol-dispatched CALL @p call
 * can reach — every struct that PROVIDES the named protocol slot
 * (struct_provides_slot: same name, same return + param ctypes), paired with
 * its own implementation. Returns the TOTAL number of such pairs, which may
 * exceed @p cap — only @p cap of them are written, so a caller MUST refuse a
 * result greater than @p cap rather than use a truncated list. Zero when
 * @p call is not a protocol dispatch at all.
 *
 * Read by node_is_proto_async_dispatch (the shape test), the admission gate
 * (which runs the per-callee fences once per pair), the spawn graph (every
 * pair is a CHILD) and the dispatch-switch emitter — so none of the four can
 * disagree about which bodies a dispatch reaches. */
size_t proto_dispatch_impls(const cg_t *cg, const velo_ast_node_t *call,
                            const velo_ast_node_t **sds,
                            const velo_ast_node_t **mds, size_t cap);
/* is @p n a method CALL on a PROTOCOL-typed receiver at least one
 * of whose reachable implementations is effectively ASYNC? Such a call cannot
 * lower as a plain call to the dispatch thunk (a parking implementation emits
 * no plain symbol — protocol_dispatch_ok (codegen_copy_internal.h) is the fence
 * that says so); it takes the sync-call-to-async shape instead, with the tag
 * switch choosing WHICH concrete child to spawn. Shape only — call_to_async_ok
 * judges admissibility, as for every other member of that family.
 *
 * A third arm of node_is_async_user_call / node_has_async_call, mirroring the
 * runtime="complex" @extern arm beside it: the whole pipeline (owner shape,
 * synthetic future temp, await park, state counting) is shared, and only the
 * SPAWN half branches.
 *
 * NOT DEPTH-BOUNDED: a struct that implements the
 * protocol and dispatches through the SAME protocol inside its implementing
 * method (a composite, e.g. a `Router`) is one of the dispatch's own
 * implementations, so a naive re-entry with a RESET budget on every hop
 * looped forever there — a stack-overflow SIGSEGV in the emitter, pinned by
 * `native_protocol_composite_self_dispatch`. Threading `depth - 1` through
 * fixed the crash but not the underlying asymmetry (exhausting
 * the budget was not a decline — the task classified sync and the generated
 * C failed to compile). Reading task_is_async_eff's O(1) reachability
 * closure instead of recursing fixes both at once: the closure visits each
 * declaration exactly once (so a self-dispatching composite cannot loop —
 * `native_protocol_composite_self_dispatch` still pins the crash, now for a
 * different reason: nothing to overflow), and it has no depth to exhaust, so
 * no entry-vs-nested asymmetry is even expressible. */
bool node_is_proto_async_dispatch(const cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *n);
/* The arguments ARM @p arm of call @p call through a function value spawns
 * its child with, bound to the child's parameters into @p res: the call's own
 * argument for a parameter it supplies (a task value's i-th, a forwarding
 * lambda's parameter by name), the lambda body's capture name otherwise
 * (read from the record at the spawn). False when they do not bind. Read by
 * the admission (fnval_async_dispatch_ok) and the dispatch emitter
 * (lower_native_fnval_dispatch_spawn), so both see one vector. */
/* Does binding @p st (a LET or ASSIGN) hold its sync call @p call's result
 * at another type than the call's (int into float, a variant into its sum,
 * T into T | None)? Then the park reads the call's own type into a temp and
 * the binding converts it (emit_async_call_park_bind; for a call through a
 * function value, emit_async_fnval_call_bind, whose in-place arm fills the
 * same temp); the gate's async_call_bind_type_ok declines the shapes that
 * cannot. */
bool async_call_bind_converts(const velo_ast_node_t *st,
                              const velo_ast_node_t *call);
/* Can binding @p st (a LET / ASSIGN) of a sync call that can wait take its
 * result? Yes unless async_call_bind_converts and the call is a
 * runtime="complex" @extern's struct result (read through the binding's
 * name, so it lands unconverted); that declines by name.
 * True for every other statement. Read by every gate site that admits the
 * binding root (the statement gate's LET / ASSIGN, the Domain body, the park
 * gate, the WITH body scan). */
bool async_call_bind_type_ok(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *st);
struct cg_fnval_arm; /* codegen_types_internal.h */
bool fnval_arm_bind(const cg_t *cg, const velo_ast_node_t *call,
                    const struct cg_fnval_arm *arm, velo_bind_result_t *res);
/* A CALL resolving to a runtime="complex" @extern (S7b) — the one
 * spelling; rides node_is_async_user_call's whole pipeline. */
bool node_is_complex_extern_call(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *n);
bool node_is_async_user_call(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *n);
bool call_to_async_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* True if @p st is an admitted sync-call-to-async root — a bare CALL
 * (including a `match f(...):` subject, via hoisted_async_call_ok) or
 * a TRYPROP wrapping one, bound or discarded. Not static: see
 * its own doc (codegen_classify_await.c) — called from the task-top statement
 * walk, task_has_async_call_root / subtree_has_async_call_root (all
 * codegen_classify_await.c),
 * and async_branch_ok's and domain_branch_ok's own
 * CG_STMT_TRYPROP_ROOT arms (codegen_gate_park.c / codegen_gate_domain.c), the
 * ONE predicate every one
 * of them classifies this shape through. */
bool stmt_is_async_call_root(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *st);
bool stmt_is_complex_none_call(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *st);
bool task_has_async_call_root(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *task);
/* A task that owns a nursery: a `with Domain()`, or the implicit owner a
 * root-position sync-call-to-async creates. */
bool task_is_owner_shape(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *task);

/* `recv(ch)`, or `ask(ch, v)` on a request channel — the two value-delivering
 * channel parks, which share every gate and walker (the
 * definition's doc says why). */
bool node_is_chan_recv(const velo_ast_node_t *n);
/** `recv(ch, timeout=d)` or `ask(ch, v, timeout=d)`: a recv (an ask is one,
 *  node_is_chan_recv) whose result is `T ! TimeoutError`. */
bool node_is_timed_recv(const velo_ast_node_t *n);
/** The `timeout=` KWARG of a timed recv or ask @p n (its last item). */
const velo_ast_node_t *timed_recv_timeout_kw(const velo_ast_node_t *n);
/** Does @p n's subtree hold a timed recv? Read by the fallible latch (a bad
 *  timeout faults) and by the async frame's deadline members. */
bool node_has_timed_recv(const velo_ast_node_t *n);
/** The type a recv or an ask DELIVERS: its result type, or a timed one's
 *  ok half. Read by every site that classifies the delivered payload:
 *  recv_call_ok, emit_async_recv_park_into, node_recvs_byref_chan,
 *  node_recvs_envelope and the spawn gate's channel-carry rule. */
const struct velo_lang_type *recv_payload_type(const velo_ast_node_t *n);
/** ctype_of_type(recv_payload_type(@p n)). */
cg_ctype_t recv_payload_ctype(const velo_ast_node_t *n);

/* `for x in ch` over a channel: the loop-head recv that ends the
 * loop, instead of faulting, when the channel is closed and drained. It parks
 * exactly like a `recv` bind (emit_async_recv_park_into with the loop var as
 * the destination and the loop's done label as the clean-end target), so
 * every reader that treats a recv as a park position asks this too:
 * node_has_async_impl, node_recvs_byref_chan,
 * native_block_park_count's LOOP_PARK arm, collect_region_slot_walk,
 * binding_ctype, native_park_loop_ok / chan_for_ok, emit_async_loop.
 * (node_has_chan_close is deliberately NOT one: only a real close() can close
 * a channel, so without one the loop never ends -- as on the VM -- and arming
 * the closed latch there would emit checked sends in a task with no
 * `velo__err`.) */
bool node_is_chan_for(const velo_ast_node_t *n);
/** A plain `for line in <file>`: under the pipe latch its loop head parks. */
bool node_is_file_for(const velo_ast_node_t *n);

/* The delivered ELEMENT type of the `for` over a channel @p n (the channel's
 * element, resolved), NULL when @p n is not one. THE one spelling of "what
 * does a chan-for hand its loop var", read by chan_for_ok, node_recvs_byref_
 * chan, collect_region_slot_walk and emit_async_recv_park_into's chfor arm. */
const struct velo_lang_type *chan_for_elem_type(const velo_ast_node_t *n);

/* True if the chan-for @p n delivers an element the receiver must KEEP its
 * region for (chan_payload_keeps_region): adopted per pass, region-slot
 * candidate. Same four readers as chan_for_elem_type. */
bool chan_for_elem_byref(const velo_ast_node_t *n);

/* True if a channel payload of ctype @p ct rides the region + envelope
 * transport (a velo_cgchan_env pointer in the slot) rather than the slot's
 * own 64 bits: a boundary_value_is_byref value, a per-shape tuple, or a
 * by-value `T | None` record (16 bytes). Read by node_is_chan_byref_send,
 * the send / ask / reply builders, the recv / ask decode, the channel
 * gates (chan_req_value_ok, recv_call_ok, recv_bind_ok, chan_for_ok),
 * chan_payload_keeps_region and the envelope include latch
 * (codegen_feature.c's node_has_byref_chan_use). */
bool chan_payload_rides_envelope(cg_ctype_t ct);

/* True if a received channel payload of ctype @p ct still points into its
 * envelope's region after the read, so the receiver ADOPTS and keeps the
 * region (a region pool member or a per-binding slot). A by-value `T | None`
 * is copied out and its region destroyed at once, so it keeps none. Read by
 * chan_for_elem_byref, node_recvs_byref_chan, collect_region_slot_walk and
 * emit_async_recv_park_into. */
bool chan_payload_keeps_region(cg_ctype_t ct);

/* True if a channel payload of ctype @p ct is a CHANNEL: the slot carries a
 * counted reference (velo_cgchan_send_chan retains it at the send; the
 * receiver adopts it into its velo__chans, velo_cgchan_adopt). Read by the
 * send gate (native_expr_ok's send arm), recv_call_ok, chan_for_ok,
 * lower_call_chan_send, emit_async_recv_park_into, lower_chan_encode /
 * lower_chan_decode and chan_join_items (a received channel is a pool
 * handle). */
bool chan_payload_is_counted(cg_ctype_t ct);

/* True if a channel payload of ctype @p ct rides the raw int64 slot BY VALUE:
 * an int (a char is one natively), a float, a bool or an enum
 * (lower_chan_encode / lower_chan_decode's plain arms). Read by the send gate
 * (native_expr_ok's send arm), chan_req_value_ok, recv_call_ok and
 * chan_for_ok. */
bool chan_payload_is_word(cg_ctype_t ct);

/* The C type name of a BY-VALUE envelope payload @p t (a per-shape tuple's
 * tup_cname_buf, an optional's opt_cname_buf) into @p buf; false when @p t
 * is neither or cannot be named. */
bool chan_byval_payload_cname_buf(const cg_t *cg,
                                  const struct velo_lang_type *t, char *buf,
                                  size_t cap);
/* `ask(ch, v)` alone — for the readers that must tell it from a recv: the
 * post half of the shared park emitter, and the gate's request-side check. */
bool node_is_chan_ask(const velo_ast_node_t *n);
/* `reply(ch, v)` on a request channel: a non-parking statement that needs
 * the task. */
bool node_is_chan_reply(const velo_ast_node_t *n);
/* Whether the channel expression @p chn is a request channel, through the
 * one velo_lang_chan_type_is_request predicate. */
bool node_chan_is_request(const velo_ast_node_t *chn);
/* The type a send/ask (request element) or reply (reply type) ships. */
const struct velo_lang_type *chan_op_payload_type(const velo_ast_node_t *n);
/* `close(ch)` on a CHANNEL — and nothing else: not the File/Socket close
 * (type-dispatched) and not a shadowing USER task (the checker's aux is
 * authoritative). The one predicate every codegen site shares. */
bool node_is_chan_close(const velo_ast_node_t *n);
/* A channel `send` in statement position — the one spelling of that shape,
 * shared by the gates and by stmt_is_bounded_send_park below. */
bool stmt_is_chan_send(const velo_ast_node_t *st);
/* A channel `close` in statement position (`close(ch)` as a bare EXPR_STMT)
 * — the statement-shaped twin of node_is_chan_close, needed by any walker
 * that recognises statement SHAPES rather than bare calls. */
bool stmt_is_chan_close(const velo_ast_node_t *st);
/* A `reply(ch, v)` in statement position — the shape
 * classify_async_stmt names CG_STMT_CHAN_REPLY. */
bool stmt_is_chan_reply(const velo_ast_node_t *st);
/* A bounded-program SEND statement — the shared park-point predicate for the
 * count family, the top-level statement loop, emit_async_branch's nested-send
 * arm, and the generator net. */
bool stmt_is_bounded_send_park(const cg_t *cg, const velo_ast_node_t *st);

/* Under the pipe latch: a print or write statement, which drains after it, or
 * a read bound whole to a name or discarded, which fills before it. Read at
 * classify_async_stmt, the park census and the top-level and branch walkers. */
bool stmt_is_io_park(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st);

/** The program has FILE PARK SITES (velo/lang/file_park_plan.h). */
bool cg_has_file_sites(const cg_t *cg);

/** Is @p n a FILE PARK SITE: a File read or write CALL, or a `for` over a
 *  File, where the file latch parks? */
bool cg_file_site(const cg_t *cg, const velo_ast_node_t *n);

/** Does the `for` over a File @p n park at its loop head: under the pipe
 *  latch, or as a site? Read by the async loop emitter, the census and the
 *  async classifiers. */
bool cg_file_for_parks(const cg_t *cg, const velo_ast_node_t *n);

/** Is @p n a File read CALL stamped a site: inside an expression, the park
 *  hoist binds it to a temp (ph_is_park_call), which then fills as a LET. */
bool node_is_file_read_site(const cg_t *cg, const velo_ast_node_t *n);

/** Is @p n a File read CALL in a program under the pipe latch, where every
 *  read parks: inside an expression, the park hoist binds it to a temp
 *  (ph_is_park_call), which then fills as a LET (stmt_is_io_park). */
bool node_is_pipe_read(const cg_t *cg, const velo_ast_node_t *n);
/** A `write(f, s)` that drains under the pipe latch (a park position only
 * bare or bound: stmt_io_park_write); the park hoist binds it anywhere else. */
bool node_is_pipe_write(const cg_t *cg, const velo_ast_node_t *n);

/** Does @p n hold an `if`/`while`/`match` head or a `for` iterable with a
 *  stamped File read in it? The park hoist moves each such read to a LET
 *  before the statement, so one left there has no park position: the task
 *  gate declines it (codegen_native.c). */
bool node_has_unhoisted_file_read(const cg_t *cg, const velo_ast_node_t *n);

/* The read call @p st fills for, or NULL for a write. */
const velo_ast_node_t *stmt_io_park_read(const velo_ast_node_t *st);
/** The `print(...)` / `write(...)` call @p st drains after under the pipe
 * latch: a bare one, or a `write` bound by a LET;
 * else NULL. */
const velo_ast_node_t *stmt_io_park_write(const cg_t *cg, uint16_t mod,
                                          const velo_ast_node_t *st);

/** The row with park-site ops (velo_nat_park_has_site: OFFLOAD, or REGEX's
 *  steps) @p call calls, or NULL. */
const struct velo_lang_native *call_offload_row(const velo_ast_node_t *call);

/** Is @p call an `open()` stamped a FILE PARK SITE? It parks on the `open`
 *  row's offload ops (velo_lang_open_call_t). */
bool call_is_open_site(const cg_t *cg, const velo_ast_node_t *call);

/** Does the program hold an `open()` at a site (call_is_open_site)? It
 *  then gets velo_cgopen_finish_eu beside velo_cgopen_eu. */
bool cg_has_open_site(const cg_t *cg);

/** The offload ops @p call runs on at a site: an offload row's, or the
 *  `open` row's for an `open()`; NULL for any other call. */
const velo_lang_offload_ops_t *call_offload_ops(const velo_ast_node_t *call);

/** The offload row's CALL a FILE PARK SITE statement @p st makes (`f(...)`,
 *  `x = f(...)`), or the `open()` of `x = open(...)` with or without a
 *  postfix `!`, or NULL. THE ONE KEY for that park: stmt_is_io_park
 *  answers true for it, emit_async_io_park lowers it, the task's struct
 *  carries the slot (task_has_offload_site), and node_has_socket_park
 *  leaves it out (it waits on a future, not on a descriptor). */
const velo_ast_node_t *stmt_offload_call(const cg_t *cg,
                                         const velo_ast_node_t *st);

/** Does @p task hold an offload park (stmt_offload_call)? Its struct then
 *  carries the `velo__oslot` slot, ended by terminate and by the settle. */
bool task_has_offload_site(const cg_t *cg, const velo_ast_node_t *task);

/** Does @p task hold an offload park whose row STEPS (its ops' @c step,
 *  VELO_NAT_PARK_REGEX)? It then yields between two quanta, so its state
 *  machine re-enters on VELO_TASK_STATUS_YIELD as a coop loop's does. */
bool task_has_step_site(const cg_t *cg, const velo_ast_node_t *task);
/* A served Dict op (velo_ast_call_kind_is_served_op): ONE park position.
 * Read by node_has_async_impl (the task parks), the park hoist (a unit),
 * native_expr_ok (declined off its root) and stmt_served_call. */
bool node_is_served_op(const velo_ast_node_t *n);
/* The served Dict op at @p st's root, the one shape CG_STMT_SERVED_PARK
 * lowers (a bare op, `x = op`, `x: T = op`), else NULL. Read by
 * classify_async_stmt, native_stmt_ok's served arms and the emitter. */
const velo_ast_node_t *stmt_served_call(const velo_ast_node_t *st);
/* Does @p task's own body hold a served Dict op (its task struct then holds
 * the op's future, velo__sv)? Read where the struct is declared, at
 * velo__terminate and at the task's teardown. */
bool task_has_served_site(const velo_ast_node_t *task);

/* Under the pipe latch: is print or write call @p call one the VM runs WITHOUT
 * parking (vm->no_park: a generator body, a `__str__` no source calls
 * explicitly, a cancel-time cleanup)? Such a write is tried in place and a
 * full pipe faults, so it is no park position. THE ONE ANSWER: the gate, the
 * async classifier and the emitters read it (node_is_pipe_io,
 * stmt_is_io_park, lower_native_print_stmt, the write lowering). Built by
 * cg_nopark_io_build; false for every call before it ran. */
bool cg_io_no_park(const cg_t *cg, const velo_ast_node_t *call);

/* How many calls the plan holds. */
size_t cg_io_no_park_count(const cg_t *cg);

/* Build cg->nopark (nopark_plan.h) for the program; latches an out-of-memory
 * failure. */
void cg_nopark_io_build(cg_t *cg);

/* Free cg->nopark. */
void cg_nopark_io_fini(cg_t *cg);

/* Under the pipe latch: a print or File operation under @p n that no park
 * position hosts, a `for` over a File, or one in a defer body. */
bool node_has_stray_pipe_io(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n);

/* True when @p n mints a pipe. */
bool node_has_pipe(const velo_ast_node_t *n);
/* Does @p n name set_stdin, set_stdout or set_stderr? */
bool node_has_set_stdio(const velo_ast_node_t *n);
/* A `send(ch, v)` whose element crosses BY REFERENCE — lowered as a BLOCK from
 * lower_native_stmt's EXPR_STMT arm (it builds a region + envelope), never as
 * an expression. Gate and emitter both key off this one predicate. */
bool node_is_chan_byref_send(const velo_ast_node_t *n);

/* Defined in codegen_classify.c, codegen_classify_call.c and
 * codegen_classify_await.c. */
bool node_is_reqchan_op(const velo_ast_node_t *n);
bool node_has_byref_chan_send(const velo_ast_node_t *node);
int spawn_graph_index(const cg_spawn_graph_t *g, const velo_ast_node_t *d);
bool node_has_async_call(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *n);
/* struct_param_cross_mode (codegen.c) is the first of its three readers; it
 * is defined in codegen_classify_call.c beside node_spawns_with_bare_name, the
 * last of the three AST walkers it dispatches to — see that definition's own
 * doc, for the full contract. */
bool cg_cross_req_ok(const cg_t *cg, velo_lang_cross_req_t req,
                     const velo_ast_node_t *decl, const velo_ast_node_t *prm);
bool complex_extern_signature_ok(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *decl);
bool noreturn_extern_signature_ok(const cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *decl);
bool task_has_async_call_any(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task);
bool node_has_futures(const velo_ast_node_t *node);

/* Defined in codegen_classify.c. */
const velo_ast_node_t *proto_dispatch_slot(const cg_t *cg,
                                           const velo_ast_node_t *call);

/* Defined in codegen_classify_call.c. */
bool call_to_async_ok_ex(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         bool allow_void);

#endif /* VELO_LANG_CODEGEN_CLASSIFY_INTERNAL_H */
