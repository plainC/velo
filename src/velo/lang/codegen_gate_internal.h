/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_gate_internal.h
 * @brief C backend seam: the expression/statement/block gates.
 *
 * The native_*_ok family, split by concern into codegen_gate.c
 * (native_expr_ok), codegen_gate_pattern.c (range shapes, match patterns,
 * comprehensions), codegen_gate_tryprop.c (postfix-`!` roots and park
 * operands), codegen_gate_spawn.c (spawn / select), codegen_gate_domain.c
 * (the Domain body),
 * codegen_gate_park.c (park binds, park loops, the async branch/if/match
 * gates), codegen_gate_stmt.c (native_stmt_ok / native_block_ok, the generator
 * body gate) and codegen_gate_escape.c (the region-slot escape gate), plus the
 * one async statement-shape classifier. The family is mutually recursive; each
 * gate's doc comment is on its definition unless it is given here. The
 * task-level gates live in codegen_copy_internal.h (task_is_native) and
 * codegen_internal.h (program_is_native). Map of every seam:
 * codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_GATE_INTERNAL_H
#define VELO_LANG_CODEGEN_GATE_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* ONE statement-shape classifier, so a walker that decides
 * per-statement how to gate/emit/count/thread an async construct asks THIS
 * question instead of re-deriving its own answer. Without it,
 * domain_branch_ok, async_branch_ok, emit_async_branch, native_block_park_count
 * and while_is_recv_loop's tail check would each run their OWN sequence of
 * `st->kind == …` / `stmt_is_…` tests over the same statement, and any one
 * could miss a shape its siblings have (a with-file BLOCK splice, a bare
 * `close`, a recv-loop tail close, a discarded recv). The outside chains read
 * it too: emit_native_async_run's top-level walk, and
 * task_inst_is_native_impl's task_top_stmt_admits /
 * task_top_stmt_is_container). A missing arm reads as a
 * wrong DECLINE at best; native_block_park_count's, undercounted, aborts the
 * `state_drift` assert (codegen_async.c) at worst.
 *
 * The enum names the SHAPE, not the raw AST kind: several distinct
 * `VELO_AST_LET`/`VELO_AST_ASSIGN` nodes classify differently depending on
 * their right-hand side (a bind to `spawn`, to `await`, to a sync call to an
 * async task, …), and the loop shapes (coop / recv-first / plain-park) share
 * one `VELO_AST_WHILE`/`VELO_AST_FOR` kind. classify_async_stmt answers
 * "which shape is this, syntactically" — it does NOT decide admissibility;
 * that stays with each walker's own native_*_ok / emit_* call, made from
 * inside its own `case`. A shape being legal in one context and not another
 * (e.g. CG_STMT_SPAWN_BIND has no nursery to spawn against outside a
 * `with Domain()`) is exactly why each walker still gets its own switch: it
 * decides yes/no/how per shape, but it cannot forget to decide at
 * all, because every switch below is written with NO `default:` label and
 * `-Werror=switch` (src/CMakeLists.txt) turns an unhandled enum value into a
 * compile error in every one of them at once.
 *
 * ORDER MATTERS for the three loop shapes only (a coop loop's own test does
 * not exclude a recv-first body, and a recv-loop's own test does not exclude
 * `flag`), so classify_async_stmt tries CG_STMT_LOOP_COOP before
 * CG_STMT_LOOP_RECV before CG_STMT_LOOP_PARK, mirroring emit_async_branch's
 * own dispatch order — every other shape's test is mutually exclusive by
 * construction (a disjoint AST-kind precondition), so its position in the
 * sequence is not load-bearing.
 *
 * CG_STMT_PLAIN is the terminal bucket: none of the special forms matched,
 * so the statement is either an ordinary native statement or something a
 * walker's own native_stmt_ok / node_has_async(_or_call) /
 * stmt_has_joining_escape
 * fallback still declines — that finer-grained verdict is each walker's own,
 * not the classifier's. classify_async_stmt itself only ever returns
 * CG_STMT_PLAIN for a statement kind it structurally recognises as
 * ordinary; an AST kind it has never been taught about at all (this file's
 * own `whitelist` array) is a cg_fail, never a silent CG_STMT_PLAIN — the
 * language growing a new statement-position construct must touch this
 * function, or every program that uses it reports a clean internal-error
 * decline instead of silently mis-classifying. */
typedef enum {
    CG_STMT_PASS,              /* `pass` */
    CG_STMT_BREAK_CONTINUE,    /* a bare `break`/`continue` -- special only
                                * to the EMITTER (it may need a `goto`
                                * rather than a literal break/continue,
                                * depending on lctx); the gates treat it as
                                * an ordinary native statement */
    CG_STMT_SLEEP,             /* a `time.sleep(<dur>)` park */
    CG_STMT_CANCEL,            /* `cancel <domain>` */
    CG_STMT_RETURN,            /* a statement-level `return` */
    CG_STMT_WITH_DOMAIN,       /* `with Domain(): …` (nested or top-level) */
    CG_STMT_BLOCK,             /* a desugared BLOCK spliced in (with-file /
                                * destructuring unpack) */
    CG_STMT_FAIL,              /* a statement-level `fail <expr>` */
    CG_STMT_TRYPROP_ROOT,      /* a bare `!` root: `<expr> !`, `x = f() !`,
                                * `x: T = f() !` */
    CG_STMT_SELECT,            /* `select:` over spawned futures */
    CG_STMT_IF,                /* an `if`/`elif`/`else` chain, park-bearing or
                                * not -- UNCONDITIONAL: each consumer
                                * re-checks node_has_async_or_call (and, only
                                * the emitter, an own break/continue needing
                                * a resumable loop's goto) itself, since
                                * whether a park-free one still needs special
                                * routing differs per consumer */
    CG_STMT_AWAIT_EXPR,        /* an expression-position await:
                                * `r = r + await h`, `match await h:` */
    CG_STMT_MATCH,             /* a `match` statement, park-bearing or not --
                                * UNCONDITIONAL, for the identical reason
                                * CG_STMT_IF is */
    CG_STMT_LOOP_COOP,         /* a `coop while`/`coop for` */
    CG_STMT_LOOP_RECV,         /* a recv-first `while` that
                                  while_lowers_as_recv_loop admits */
    CG_STMT_LOOP_PARK,         /* a plain `for`/`while` whose body parks or
                                * calls an async callee each iteration, or
                                * that a labelled jump leaves or that holds a
                                * `d.cancel()` (loop_lowers_resumable) */
    CG_STMT_SOCKET_PARK_BIND,  /* `x = accept(s)` / `sock_recv`/`sock_read`
                                * / a `tls` bespoke park op */
    CG_STMT_COMPOUND_AWAIT,    /* `target += await X` */
    CG_STMT_SPAWN_BIND,        /* `name = spawn …` */
    CG_STMT_AWAIT_BIND,        /* `name = await <future>` */
    CG_STMT_ASYNC_CALL_BIND,   /* `name = <sync call to an async task>` —
                                * the CPLX-LOOP-ROOT hoist */
    CG_STMT_RECV_BIND,         /* `name = recv(ch)` */
    CG_STMT_RECV_DISCARD,      /* a bare, discarded `recv(ch)` */
    CG_STMT_COMPLEX_NONE_CALL, /* GIR1: a bare `-> None` complex-extern call
                                */
    CG_STMT_HOISTED_CALL_DISCARD, /* a bare discarded call to a
                                   * parking velo task */
    CG_STMT_CHAN_SEND,            /* a channel `send` statement */
    CG_STMT_IO_PARK,              /* under the pipe latch, a print, write or
                                     File read at a park position */
    CG_STMT_SERVED_PARK,          /* a served Dict op at the statement's
                                     root (stmt_served_call) */
    CG_STMT_CHAN_REPLY,           /* a bare `reply(ch, v)` on a request
                                   * channel: never parks,
                                   * lowered like a close */
    CG_STMT_CHAN_CLOSE,           /* a bare `close(ch)` statement
                                   */
    CG_STMT_PLAIN,                /* none of the above: an ordinary native
                                   * statement, vetted (or declined) by the
                                   * caller's own native_stmt_ok /
                                   * node_has_async(_or_call) /
                                   * stmt_has_joining_escape fallback */
} cg_stmt_shape_t;
/* The deepest struct-in-struct match pattern: the gate (native_pat_fields_ok)
 * refuses deeper, and the emitter's fixed accessor path (pat_acc_t) is sized
 * by it -- ONE constant so they cannot drift. */
#define VELO_CG_PAT_MAX_DEPTH 8

/* Defined in codegen_gate_tryprop.c (the `!` forms), codegen_gate.c
 * (native_expr_ok) and codegen_gate_pattern.c (range_step_pos_literal). */
/* the whole-statement `!` over a PARKING operand, in the
 * positions a walker hoists it from (codegen_gate_tryprop.c; its doc lists
 * every reader). */
const velo_ast_node_t *stmt_tryprop_park_prop(const cg_t *cg, uint16_t mod,
                                              const velo_ast_node_t *st);
/* the one `!` NESTED in a return value / LET init / ASSIGN rhs /
 * print-statement argument that lowers (its doc, codegen_gate_tryprop.c, lists
 * every reader), else NULL. */
const velo_ast_node_t *stmt_nested_tryprop(const cg_t *cg, uint16_t mod,
                                           const velo_ast_node_t *st);
/* The ONE root `!` of the subscript store `place[key] = value` (the value's or
 * the key's) that is hoisted ahead of it, else NULL (not such a store, a `!`
 * that does not lower, or two). Its doc is on the definition
 * (codegen_gate_tryprop.c). */
const velo_ast_node_t *subscript_store_tryprop(const cg_t *cg, uint16_t mod,
                                               const velo_ast_node_t *st);
/* A postfix-`!` in a BOUND root position (a LET init / a plain `=` RHS:
 * native_stmt_ok's LET and ASSIGN arms); see tryprop_root_ok's doc
 * (codegen_gate_tryprop.c) for the sync-call-to-async split. Its DISCARDED
 * twin, below, serves the bare statement and the `return` value; both share one
 * body, differing only on a `None ! E` operand. */
bool native_tryprop_root_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n);
/* The DISCARDED-root twin, admitting a `None ! E` operand;
 * its doc is on the definition (codegen_gate_tryprop.c). */
bool native_tryprop_discard_ok(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *n);

/* The expression/block gates the task-level gates recurse through. */
bool native_expr_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* Is the gate walking a lambda's body? A parking callee's plain-symbol
 * decline there names the lambda: the task-call arm (codegen_gate.c) and the
 * method-call and protocol-method arms (codegen_gate_call.c). */
bool cg_gate_in_lambda_body(void);
/* Defined in codegen_expr_keyed.c: set.pop(), d.pop(k[, default]) and
 * d.popitem() (the gate half of lower_call_keyed_removers). */
bool native_keyed_pop_ok(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *n);
/* Defined in codegen_gate_call.c: the builtin and method-call half of
 * native_expr_ok's CALL arm. *@p handled is false when @p n is neither (the
 * caller then gates it as a call to a user task by name); else the verdict. */
bool native_call_builtin_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n, bool *handled);
/* A bulk call (extend, the Set algebra, the Dict merge, a shared bulk op):
 * *@p handled, and whether it lowers with its source native or the
 * comprehension @p hoisted (stmt_hoisted_comp_src; NULL in expression
 * position). */
bool native_bulk_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         const velo_ast_node_t *hoisted, bool *handled);
/* The comprehension a bulk-call statement builds into a temp before the call
 * (`xs.extend([f(x) for x in ys])`, `s |= {v for v in r}`), else NULL. Read by
 * native_stmt_ok's EXPR_STMT arm (admission) and lower_native_stmt_body's
 * (the hoist). */
const velo_ast_node_t *stmt_hoisted_comp_src(const cg_t *cg, uint16_t mod,
                                             const velo_ast_node_t *st);

/* codegen_shared.c: the shared collections. A shared-collection builtin
 * call: *handled, and whether it lowers. */
/* Defined in codegen_served.c: a served Dict call in an expression (the
 * construction; an op declines off its root), and the statement whose root
 * is one (stmt_served_call), CG_STMT_SERVED_PARK's admission. */
bool cg_served_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       bool *handled);
bool cg_served_park_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st);
bool cg_shared_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       bool *handled);
/* A bulk op on a shared collection (VELO_AST_CALL_BUILTIN_SHARED_BULK) whose
 * source is native, or is @p hoisted (native_bulk_call_ok). */
bool cg_shared_bulk_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                       const velo_ast_node_t *hoisted);
/* `d[k] [op]= v` / `del d[k]` on a shared Dict, `xs[i] = v` on a shared
 * List (n->a is the INDEX). */
bool cg_shared_stmt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* The range step is a positive int literal, or absent (the inlined count-loop
 * shape). */
bool range_step_pos_literal(const velo_ast_node_t *call);
/** A `range(...)` call with 1-3 native int args; the step is not judged. */
bool range_args_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call);
/** A non-zero int-literal step (negative allowed), or the default step. */
bool range_step_literal_nonzero(const velo_ast_node_t *call);
/** The sign @p call's step is known to have: 1 for a positive int literal or
 * the default step, -1 for a negative literal (`-2`), 0 when only the run
 * knows it (any other expression, a `0` literal included). Picks the form of
 * the resumable range's head and back-edge tests (emit_range_resumable_head /
 * emit_range_resumable_next) and whether its step is persisted
 * (range_resumable_computed_step, the generator's `velo__gstep<n>`). */
int range_step_literal_sign(const velo_ast_node_t *call);

/* Defined in codegen_gate_pattern.c, except chan_park_operand_ok
 * (codegen_gate_tryprop.c). */
bool native_range_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *node);
bool native_list_pattern_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *pat);
bool native_tuple_pattern_ok(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *pat);
/* Whether @p subj (of ctype @p st) is a Dict subject the mapping-pattern
 * gate and emitters take: a str- or int-keyed Dict, or a composite-keyed one
 * (lower_dict_match_find). Read by the sync and the park match gates. */
bool native_dict_subject(const velo_ast_node_t *subj, cg_ctype_t st);
bool native_dict_pattern_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *pat,
                            const velo_ast_node_t *subj);
bool native_any_pattern_ok(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *pat);
bool native_scalar_pattern_ok(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *pat, cg_ctype_t want);
bool native_int_pattern_ok(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *pat);
bool native_str_pattern_ok(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *pat);
bool native_enum_pattern_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *pat);
cg_ctype_t comp_target_ctype(const velo_ast_node_t *comp);
bool native_comprehension_ok(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *comp);
/** native_comprehension_ok for a comprehension a statement builds into a
 * local or returns: its element may also be a root `!` (comp_elem_tryprop).
 * Every other context declines such an element by name. */
bool native_comprehension_bound_ok(const cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *comp);
/** The element `!` of the innermost level of @p comp (`[f(x)! for x in xs]`)
 * when it lowers (a LIST or SET element, a non-parking fallible operand),
 * else NULL. Readers: native_comp_level_ok (admission) and
 * lower_native_comprehension (the hoist inside the innermost loop). */
const velo_ast_node_t *comp_elem_tryprop(const cg_t *cg, uint16_t mod,
                                         const velo_ast_node_t *comp);
/** The comprehensions inside @p exprs[0..n) (in evaluation order) that can
 * be built into temps AHEAD of the expressions, written to @p out: each one
 * whose earlier evaluation reorders nothing the VM would see, which holds
 * when everything evaluated before it is a local, a literal or an earlier
 * hoisted comprehension. -1 when a comprehension sits anywhere else (under
 * `and`/`or`, a conditional, a lambda, after a call or a field read) or
 * past CG_MAX_COMP_HOISTS. Shape only; read by the print() and comprehension
 * element gates and their emitters (lower_native_print_stmt's caller,
 * lower_native_comprehension), so the two cannot disagree on the set. */
int cg_comp_hoists(const velo_ast_node_t *const *exprs, size_t n,
                   const velo_ast_node_t **out);
/** cg_comp_hoists over the element of comprehension @p comp: its element, or
 * a dict comprehension's key then value. */
int cg_comp_elem_hoists(const velo_ast_node_t *comp,
                        const velo_ast_node_t **out);
/** Whether every comprehension of cg_comp_hoists' @p comps lowers into a
 * temp of its own type (native_comprehension_ok). */
bool cg_comp_hoists_ok(const cg_t *cg, uint16_t mod,
                       const velo_ast_node_t *const *comps, int n);
/** Admit @p comps as values in native_expr_ok until the matching
 * cg_gate_comp_hoists_pop(<returned mark>): the gate walks the expression
 * the emitter lowers after building them. */
int cg_gate_comp_hoists_push(const velo_ast_node_t *const *comps, int n);
void cg_gate_comp_hoists_pop(int mark);
bool chan_park_operand_ok(const velo_ast_node_t *ch);

/* Defined in codegen_gate_escape.c. */
/* The escape-gated per-binding region-slot set (defined in
 * codegen_gate_escape.c): the by-ref await/select/recv binding names whose
 * adopted region is reclaimed at each re-adopt instead of pooled until
 * terminate. On an allocation failure while collecting it FAILS the program
 * (cg_fail) — the struct and run emitters each recompute the set, and a set
 * that silently lost a name in one pass but not the other would emit an
 * assignment to an undeclared field. */
void collect_region_slot_bindings(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *task,
                                  local_set_t *out);

/* The names of @p task's channel-element recv bindings (a recv bind or a
 * `for x in ch`) and `Chan()` mint bindings whose adopt or mint releases the
 * name's previous channel: the ones velo/lang/chan_bind_plan.h admits
 * (defined in codegen_gate_escape.c). Read by the struct emitter (declare
 * each hold) and the run emitter (the adopt and mint sites), recomputed from
 * the same inputs; an allocation failure FAILS the
 * program, as collect_region_slot_bindings does. A Domain join that frees the
 * pool zeroes every hold (codegen_async_domain.c). */
void collect_chan_hold_bindings(cg_t *cg, const velo_ast_node_t *task,
                                local_set_t *out);

/* Defined in codegen_gate_park.c. */
bool stmt_is_recv_bind(const velo_ast_node_t *st);
/* A bare, discarded `recv(ch)` statement — the EXPR_STMT twin
 * of stmt_is_recv_bind above; see codegen_gate_park.c's definition for why the
 * count family reads the syntactic form while the gates read
 * recv_discard_ok below. */
bool stmt_is_recv_discard(const velo_ast_node_t *st);
/* The full admission for a discarded recv — stmt_is_recv_discard's shape
 * PLUS recv_call_ok's operand rule, the one predicate every gate/emitter
 * reader shares (codegen_gate_park.c's definition names them). */
bool recv_discard_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st);

/* True if @p n is a `for` over a channel the park-loop emitter lowers (see
 * node_is_chan_for): a non-coop single-target loop over a bare channel NAME
 * (re-read per iteration, never written by the body) of a NON-request channel
 * whose element is a scalar or crosses the task boundary (the element rule
 * recv_call_ok applies to a `recv`). */
bool chan_for_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* Does a channel element of type @p elem lower where a receive delivers it
 * (a scalar or channel in the slot, else an envelope payload that crosses
 * the task boundary)? Read by chan_for_ok and native_select_ok's recv arm. */
bool chan_elem_delivered_ok(const cg_t *cg, const struct velo_lang_type *elem);
/* A `while cond: x = recv(c); …` loop the async emitter lowers as one
 * re-polling park state. */
bool while_is_recv_loop(const cg_t *cg, uint16_t mod, const velo_ast_node_t *w);
/* True if @p w is a recv-FIRST `while` that the dedicated RECV-LOOP emitter
 * (emit_async_recv_loop) lowers — i.e. while_is_recv_loop admits it. A
 * recv-first loop whose tail parks is NOT one: it is an ordinary
 * park loop (emit_async_loop). The ONE dispatch rule between the two; see its
 * definition for every reader. */
bool while_lowers_as_recv_loop(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *w);
/* True if @p bind is a recv-binding the park emitter can lower (channel a bare
 * name, element scalar or boundary-crossable). The RECV PARK's own rule, so a
 * standalone recv and a recv loop share it. */
bool recv_bind_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *bind);
/* A `coop while cond: <body>` loop the async emitter lowers as one self-looping
 * cooperative-yield state (the native counterpart of OP_COOP_TICK):
 * return- and own-break/continue-free body, side-effect-free truthy
 * condition. in_domain selects the body gate (domain-valid, so spawn/await
 * lower against the nursery, vs async-valid). */
bool native_coop_while_ok(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *w, bool in_domain);
/* A `coop for <v> in range(...): <body>` the async emitter lowers as one
 * self-looping cooperative-yield state, the persisted loop var as the index.
 * A range with any int step (for_range_resumable_ok). Also admits a
 * `coop for <v> in <list/string-name>:` (the loop var holds the element, a
 * synthetic persisted index drives iteration). in_domain selects the body
 * gate (domain-valid vs async-valid), as native_coop_while_ok above. */
bool native_coop_for_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                        bool in_domain);
/* The iterable ctypes a `coop for` lowers natively over a NON-range, INDEXED
 * collection (CT_LIST_I64 — any list element type; CT_STRING — each char a
 * 1-char string; Set deferred, see the definition). The SINGLE source of truth
 * binding the gate (for_indexed_resumable_ok), the emitter's branch selection
 * (is_indexed), and collect_resumable_loop_temps' synthetic-index minting — so
 * the admitted set is one definition, never two that drift (the gate/emitter
 * segfault trap). */
bool coop_for_iter_ctype_ok(cg_ctype_t ct);
/**
 * @brief The fault kind (its C spelling) a `for` over an iterable of ctype
 * @p ct latches when the collection changes size mid-loop, or NULL: a Dict or
 * Set step checks the key column's structural version against the one read
 * at loop entry (cgobj.h velo_cgiter_same, the VM's FOR_ITER keyed arms).
 *
 * READERS (keep this list exact): codegen_stmt.c lower_iter_ver_entry (the
 * sync loop's entry read), codegen_stmt_exit.c lower_iter_step_check (the
 * step check every loop emitter pushes) and cg_fault_tclass (the KEYED class
 * of the fault plan's FOR-STEP rule), codegen_async_loop.c emit_coop_cond
 * and emit_async_loop (the resumable loop's step check and entry read),
 * codegen_async.c scope_mark_fields_visit (the persisted entry version's
 * field), codegen_async_gen.c emit_gen_branch and the generator state struct
 * (the same for a yield-bearing `for`), codegen_feature.c
 * node_has_fallible_visit (such a loop needs the latch).
 */
const char *cg_iter_changed_fault(cg_ctype_t ct);
/**
 * @brief true when a resumable indexed `for` HOISTS its iterable —
 * one of coop_for_iter_ctype_ok's ctypes written as anything but a bare name
 * (a call, a method call, a slice, a comprehension, a field read, a literal)
 * and binding one target.
 *
 * Such an iterable is evaluated ONCE, before the loop's first pass, into a
 * persisted task-struct field `velo__for<N>_iter` (N = cg_scope_loop_ordinal)
 * that survives every park (a lazy generator's `velo__gitr<ri>` frame
 * field), and the loop re-reads that field where a bare
 * name is re-read inline — the VM's own once-materialised iterable. The
 * container lives in the task arena like every other value the setup builds
 * (allocated BEFORE the loop's own scope mark, so a per-pass rewind never
 * reclaims it), so no exit edge — break, return, fault, cancel — owes it a
 * free. A pure shape test: the gates that admit the loop decide whether the
 * expression itself lowers.
 *
 * READERS (CLAUDE.md's named-predicate rule — keep exact):
 *   - codegen_gate_park.c  for_indexed_resumable_ok (the coop / park gates'
 *                          admit, hoist_ok = true; the lazy generator's
 *                          gate passes true for any iterable but a
 *                          comprehension)
 *   - codegen_async.c  emit_async_scope_mark_fields (declares the field for
 *                      every loop classify_async_stmt sends to
 *                      emit_async_loop)
 *   - codegen_async_loop.c  emit_async_loop (fills the field at setup)
 *   - codegen_async.c  lower_for_iter_read (every re-read: the pre-guard and
 *                      back-edge conditions, the element bind)
 *   - codegen_async_gen.c  the generator state struct (declares
 *                          velo__gitr<ri>), emit_gen_branch's FOR arm (fills
 *                          it at setup) and gen_iter_read (every re-read)
 */
bool for_iter_hoists(const velo_ast_node_t *fornode);
/* A top-level `if`/`elif`/`else` whose branches are native and whose only async
 * construct is a nested `sleep` park — the async emitter lowers it as a manual
 * goto machine so the sleep can be a resume state. */
bool native_async_if_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* A `match` whose arm BODIES may park — the async emitter lowers it as a goto
 * machine, each arm-body park a resume state. A strict subset of the sync
 * MATCH gate, delegating to the SAME per-subject pattern gates: an int
 * (literal/or/wildcard/capture), enum (member literal/or/wildcard), str
 * (string literal/or/wildcard, value-compared), List[int], Dict[str,int] /
 * Dict[int,int], or error-union subject, plus an optional bool guard. Arm
 * bodies are vetted by a BRANCH gate (parks allowed) rather than
 * native_block_ok. @p in_domain picks which: true = a Domain body
 * (domain_branch_ok, so a spawn/await/recv in an arm lowers against the
 * nursery), false = a top-level / async branch body (async_branch_ok, which
 * has no nursery to spawn against). Used by the top-level whitelist (false),
 * async_branch_ok (false) and domain_branch_ok (true). */
bool native_async_match_ok(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *n, bool in_domain);
/* A plain (non-coop) park-bearing `for`(range)/`while` lowered as a resumable
 * goto-loop (emit_async_loop's plain path). @p in_domain picks the body gate:
 * true = a Domain body (spawn+await), false = a top-level / async branch body
 * (sleep/socket/recv, no nursery). Used by the top-level whitelist (in_domain
 * false) and domain_branch_ok (true). */
bool native_park_loop_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         bool in_domain);
/* True if @p node holds a `break`/`continue` for THIS loop level (not one
 * inside a nested for/while). The async emitter's IF-routing uses it to send a
 * park-free break-bearing `if` through the goto machine. */
bool block_has_own_loop_ctrl(const velo_ast_node_t *node);
/* True if @p node's subtree contains a BREAK (@p kind == VELO_AST_BREAK) or
 * CONTINUE (@p kind == VELO_AST_CONTINUE) whose label equals (@p label,
 * @p label_len), at ANY depth — directly in @p node, or past any number of
 * nested loops. A pure AST-shape predicate with no cg dependency, shared by
 * codegen_async_branch.c's own need_cont computation
 * (subtree_targets_this_continue) and the SYNC backend's label-emission
 * decision (codegen_stmt_lower.c, via
 * subtree_has_named_ctrl_beneath_nested_loop below) — ONE copy rather than two
 * hand-kept twins. */
bool subtree_has_named_ctrl_to(const velo_ast_node_t *node,
                               velo_ast_kind_t kind, const char *label,
                               uint32_t label_len);
/* True if @p node's subtree contains a BREAK/CONTINUE (per @p kind) named
 * @p label that lies BENEATH at least one nested for/while relative to
 * @p node itself — i.e. NOT directly reachable without first entering a
 * further loop. Once a nested loop is entered every match inside it counts
 * (subtree_has_named_ctrl_to, unrestricted), since all of it lies beneath
 * @p node's own top level either way.
 *
 * This is the SYNC backend's own question, and it is
 * NOT the same test as async's need_cont: a same-level named break/continue
 * there (the target IS the loop directly enclosing it) still lowers to a
 * literal C `break;`/`continue;` — byte-identical to an unnamed one, since
 * the real C loop already does exactly that — so a labeled loop needs its
 * own C done/cont label ONLY when some genuinely multi-level jump, nested at
 * least one loop deeper, actually targets it; otherwise the label would be
 * declared and never referenced (a -Werror=unused-label fault). */
bool subtree_has_named_ctrl_beneath_nested_loop(const velo_ast_node_t *node,
                                                velo_ast_kind_t kind,
                                                const char *label,
                                                uint32_t label_len);
/* True if @p node's subtree holds a NAMED break/continue that
 * sits inside a for/while nested in @p node (or @p node itself, when it is a
 * loop) and whose target lies OUTSIDE @p node — a labelled jump leaving the
 * statement through a loop the SYNC emitter would own. The async/Domain
 * walkers lower a park-free statement with the sync emitter, whose loop chain
 * cannot see the goto-machine loop such a jump targets, so a statement this
 * holds for must be walked by the async walker instead: classify_async_stmt
 * (a loop, via loop_lowers_resumable), emit_async_branch's IF/MATCH routing
 * and the gates' twins (domain_branch_ok, async_branch_ok) route on it; the
 * recv-loop tail declines it. A statement holding one
 * may ALSO lower sync (a park-free `for` whose iterable is not resumable, a
 * generator body's yield-free statement): the jump is then the sync
 * lowerer's goto into the walker's loop (cg->sync_outer_lctx), declined
 * only when the plan says it owes a Domain join (sync_region_jump_owes_join).
 */
bool stmt_has_nested_loop_escape(const velo_ast_node_t *node);
/* Does @p st hold a `d.cancel()`? The sync lowerer has no arm for one (it is a
 * Domain-body statement, CG_STMT_CANCEL), so the statement holding one is
 * walked: an `if` / `match` through stmt_needs_walker, a loop through
 * loop_lowers_resumable. */
bool stmt_holds_cancel(const velo_ast_node_t *st);
/* True if the non-coop for/while @p loop must lower as a
 * RESUMABLE goto-machine loop (emit_async_loop) when an async walker meets
 * it: its body parks (node_has_async_or_call), or a labelled jump inside it
 * leaves it (stmt_has_nested_loop_escape), or it holds a `d.cancel()`
 * (stmt_holds_cancel) or an escape whose exit owes a Domain join
 * (stmt_has_joining_escape), each AND its head is resumable (a `while`, a
 * resumable range / indexed `for`, and for a cancel or a joining escape also
 * a lazy generator pull or a File — any other `for` lowers sync: its jump a
 * goto into the walker's loop, its cancel or joining escape a clean
 * decline). It reads the exit plan of the declaration in scope
 * (cg_gate_plan_exit), so a walk that asks it outside a gate or a run_fn
 * names that declaration first. ONE predicate for every
 * site that decides on it — classify_async_stmt's CG_STMT_LOOP_PARK,
 * range_resumable_computed_stop's persisted stop temp,
 * for_lowers_lazy_resumable (codegen_async.c: the lazy-pull arm and its
 * frame fields), and collect_resumable_loop_temps (codegen_async.c), the
 * one site that fields
 * the persisted index/stop (never collect_locals: it also serves SYNC
 * emitters, where a declared-but-unused C local is a -Werror fault)
 * — so the loop the walker lowers resumably is the loop whose state
 * the struct persists. */
bool loop_lowers_resumable(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *loop);

/* Defined in codegen_gate_park.c. */
/* A block admitting straight-line native + `sleep`/if-with-park (an if branch,
 * or a coop loop body). */
bool async_branch_ok(const cg_t *cg, uint16_t mod,
                     const velo_ast_node_t *block);
/* Its doc is on the definition; native_tryprop_root_ok and
 * tryprop_park_operand (codegen_gate_tryprop.c) consult it. */
bool match_subject_park_hoist_ok(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *a);
bool chan_reply_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
bool chan_byref_send_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
bool socket_park_bind_ok(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *rhs);
bool sock_send_stmt_ok(const cg_t *cg, uint16_t mod,
                       const velo_ast_node_t *call);
bool tls_park_bind_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *rhs);
/* does @p node hold a break/continue the exit plan says
 * leaves a `defer` body (its @c in_defer set, its @c target outside that
 * DEFER) — or one the plan has no entry for? The one loop-control edge no
 * walker threads; the coop / park loop gates and the generator body gate
 * decline on it (the checker rejects the edge, so this is the checker-less
 * backstop). Doc on the definition (codegen_gate_park.c). */
bool plan_jump_leaves_defer(const cg_t *cg, const velo_ast_node_t *node);
/* does @p node hold a break/continue the exit plan has NO
 * entry for (no entry, or no target)? The half of plan_jump_leaves_defer that
 * is not a checker rule: the loop gates ask it first, so that half declines
 * plainly and only the leaves-a-defer half is a CG_CHECKER_BELT. */
bool plan_jump_unplanned(const cg_t *cg, const velo_ast_node_t *node);
/* does a break/continue in @p st whose target lies OUTSIDE
 * @p st owe a `with Domain()` JOIN by the exit plan (or have no plan entry)?
 * @p st is a statement a walker hands to the SYNC lowerer: a jump out of it
 * is the sync lowerer's goto into the walker's loop (cg->sync_outer_lctx),
 * which runs the plan's defers and rewinds but cannot host a join (a park).
 * domain_branch_plain_stmt_ok declines on it. */
bool sync_region_jump_owes_join(const cg_t *cg, const velo_ast_node_t *st);
bool for_range_resumable_ok(const cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *n);
bool for_indexed_resumable_ok(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *n, bool hoist_ok);

/* The park call of a stmt_is_socket_park_bind statement. */
const velo_ast_node_t *socket_park_bind_call(const velo_ast_node_t *st);
/* A `<name> [op]= <fd-park-call>` LET/plain-ASSIGN binding -- socket-park,
 * sock_write, or a `tls` bespoke op -- or a bare `sock_send`.
 * codegen_gate_domain.c's definition names every reader. */
bool stmt_is_socket_park_bind(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *st);
/* True if @p node's subtree contains a `with Domain()`. */
bool subtree_has_domain_with(const velo_ast_node_t *node);

/* Deepest `with Domain()` nesting in the subtree (0 = none, 1 = never nests).
 * Sizes the emitted task struct's nursery ARRAY; see the definition for why
 * this is statically answerable natively but not on the VM. */
int subtree_domain_depth(const velo_ast_node_t *node);
/* True when a close STATEMENT may recycle its cell on the spot (the channel
 * never crossed a spawn and is never mentioned again). Emitter-only — a
 * false is a missed reclaim, never a decline. */
bool chan_close_recyclable(const cg_t *cg, const velo_ast_node_t *task,
                           const velo_ast_node_t *call);
/* May @p task's Domain joins free its channel pool? False when a channel (or
 * an alias or struct carrier) minted before a `with Domain()` block is
 * mentioned after it. See the rule comment in codegen_gate_spawn.c. */
bool chan_pool_frees_at_join(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task);
/* The one classifier every async/Domain statement-list walker consults —
 * see the block comment above. Never NULL-safe on @p stmt (every caller
 * already has a non-NULL block item); cg_fail()s (and returns
 * CG_STMT_PLAIN, so an already-failed cg keeps unwinding through the same
 * shape its callers already know how to no-op) for a statement kind this
 * function has not been taught, rather than guessing. */
cg_stmt_shape_t classify_async_stmt(const cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *stmt);

/* Defined in codegen_gate_spawn.c, except domain_branch_ok and
 * native_domain_ok (codegen_gate_domain.c). */
bool native_spawn_ok(const cg_t *cg, uint16_t mod,
                     const velo_ast_node_t *spawn);
bool node_has_return(const velo_ast_node_t *node);
/* A `select:` / `case` / `timeout` arm body — admissible as a DOMAIN BRANCH
 * since the arm unification (lower_native_select threads arm and timeout
 * bodies through emit_async_branch with the enclosing lctx), so an arm may
 * park and may escape via fail/`!`, with the walker emitting the Domain
 * join every escape needs. The walker emits what the counts charge, so
 * agreement is by construction rather than by a fence several comments had
 * to keep in step (a `fail` in an arm must not count an escape-join nobody
 * emits, and a `!` in an arm must not silently orphan the sibling child).
 *
 * `return` is the one escape still refused — a CROSS-BACKEND fence (the VM
 * compiler refuses it too), not a lowering gap; see the body. */
bool domain_branch_ok(const cg_t *cg, uint16_t mod,
                      const velo_ast_node_t *block);
bool native_select_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *sel,
                      bool in_domain);
bool select_is_futureless(const velo_ast_node_t *sel);
/* Mutually recursive with domain_branch_ok since a Domain body
 * may contain a nested Domain, which faces the full outer gate. */
bool native_domain_ok(const cg_t *cg, uint16_t mod,
                      const velo_ast_node_t *with);
/* does @p node's subtree hold a `return` / `fail` /
 * `!` whose exit-plan entry owes a `with Domain()` JOIN (or has no entry —
 * the conservative answer)? THE ROUTING PREDICATE for a park-free `if` /
 * `match` / loop in a Domain body: one holding such an escape is walked
 * (emit_async_if / emit_async_match, whose arms emit the join; a loop as a
 * resumable one, loop_lowers_resumable), not handed to the sync lowerer.
 * Read by domain_branch_ok's IF / MATCH arms and
 * domain_branch_plain_stmt_ok (codegen_gate_domain.c), emit_async_branch's
 * IF / MATCH routing (codegen_async_branch.c) and loop_lowers_resumable —
 * one copy, so the gate and the walker route identically. Outside a Domain
 * no escape owes a join, so an `if` or a loop there routes as before. */
bool stmt_has_joining_escape(const cg_t *cg, const velo_ast_node_t *node);

/* Defined in codegen_gate_stmt.c. */
/* cg_cross_req_ok (codegen_classify_call.c): THE ONE DISPATCH every E2
 * (VELO_LANG_CROSS_SYNC_ASYNC_ARG) and E3 (VELO_LANG_CROSS_METHOD_RECEIVER)
 * call site reads to check a crossing cell's .req, instead of calling
 * param_is_read_only / param_rw_borrow_ok /
 * node_spawns_with_bare_name itself — see its own definition's doc for the full
 * contract (every reader lives in that one TU, so it is not declared here). */
/* Native lazy generators (codegen_gate_stmt.c): the lazy-site classifier (the
 * cross-backend contract with the VM's for_iter_gen_fn) and the step-walker
 * gate for a lazy for-in site. */
const velo_ast_node_t *native_gen_lazy_callee(const velo_ast_node_t *it,
                                              const velo_ast_node_t **out_call);

/* True when @p gen is a FALLIBLE generator (`-> yields T ! E`, recorded as
 * `List[T] ! E`) — the ONE axis deciding whether its step machine carries a
 * failure outcome.
 *
 * A NAMED PREDICATE because it decides the SHAPE of an emitted C signature at
 * four sites that must agree or the C does not compile: the step PROTOTYPE and
 * the step DEFINITION (whether a `velo_cgproto *velo__gerr` out-parameter is
 * declared), and the two step CALL sites — the for-in pull (lower_native_for,
 * codegen_stmt.c) and the delegation pull (emit_gen_branch,
 * codegen_async_gen.c) — which pass it and guard on VELO_GEN_FAILED. It is also
 * read by the gate, which must not admit a fallible pull the emitter would not
 * route (FALLIBLE-GEN slice 2b).
 *
 * Keyed on the ANNOTATION NODE, the same test task_is_native's wholesale
 * decline used before this slice, and the same one native_gen_lazy_callee's
 * belt used: a generator's `!` is only ever written on its own return
 * annotation (`-> yields T ! E`), and a monomorphized clone carries a cloned
 * annotation. */
bool cg_gen_is_fallible(const velo_ast_node_t *gen);
/* The `List[T]` type a generator YIELDS INTO — its declared return type with
 * a fallible generator's `!` looked through (`-> yields T ! E` records
 * `List[T] ! E`, so the raw return type's element is the whole LIST, not T).
 *
 * ONE COPY of that unwrap, and the reason is measured, not stylistic: the
 * step's element type (gen_elem_of) and the eager collect's append element
 * type (the YIELD arm in lower_native_stmt) are two sites that MUST agree, and
 * the raw form gave `velo_list_i64 *` where `int64_t` was meant — `*velo__out
 * = i;` against a `velo_list_i64 **` out-parameter. Every OTHER reader of a
 * fallible generator's return type wants the UNION (the collect fn's C return
 * type, the ok-wrap at exhaustion), so those keep task_ret_type. */
const struct velo_lang_type *cg_gen_list_type(const velo_ast_node_t *gen);
/* The METHOD form's receiver (NULL for a flat or module-dotted callee) and
 * the ONE argument binder both pull-site emitters share with the gate. Both
 * take the UNWRAPPED call (native_gen_lazy_callee's out_call), never the
 * TRYPROP a fallible pull site writes. */
const velo_ast_node_t *cg_gen_lazy_recv(const velo_ast_node_t *call);
bool cg_gen_lazy_bind(const velo_ast_node_t *call, const velo_ast_node_t *gen,
                      velo_bind_result_t *res);
bool gen_subtree_has_yield(const velo_ast_node_t *n);
/* True when @p gen's yield-bearing loop sites fit its step struct: at most
 * VELO_GEN_MAX_DSITES delegation sites (a lazy for over a generator) and as
 * many yield-bearing range/indexed `for` sites, counted by the ONE pair of
 * collectors (codegen_async_gen.c). Read by the gate (native_gen_frame_ok,
 * a named decline) and by the struct emission and the step emission, which
 * assert it before their cg_fail. */
bool cg_gen_sites_fit(const velo_ast_node_t *gen);
/* True when the program's lazily-pulled generators (every generator a for-in
 * pulls, through delegation too) number at most VELO_GEN_MAX_LAZY, counted by
 * the ONE collector the step machinery emits from (codegen_async_gen.c). Read
 * by program_is_native (a named decline) and asserted by
 * emit_native_gen_machinery before its cg_fail. */
bool cg_gen_lazy_fits(const cg_t *cg);
/* The PULL half of a lazy for-in site's gate (the receiver and arguments,
 * and the generator body through the step-walker gate), without the
 * consumer body: native_gen_for_ok adds the sync body
 * (native_block_ok); native_park_loop_ok's lazy arm (F9) the
 * parking one (async_branch_ok / domain_branch_ok). */
bool native_gen_pull_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                        const velo_ast_node_t *call,
                        const velo_ast_node_t *gen);
bool native_block_ok(const cg_t *cg, uint16_t mod,
                     const velo_ast_node_t *block);

/* Defined in codegen_gate_stmt.c. */
/* The gate family is mutually recursive: an expression gate reaches nested
 * statements (a comprehension body), a statement gate reaches nested
 * expressions. native_expr_ok's declaration is with the gates above (it is
 * also called by the task-level gates in codegen_native.c). */
bool native_stmt_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/** Whether @p st, a statement a walker reads as its own without an arm for its
 * value, lowers: a whole-statement `!` over a parking operand (hoisted, so its
 * park does not count) or a native statement with no syntactic park. Readers:
 * async_branch_ok's closing arm and domain_return_ok (codegen_gate_domain.c).
 */
bool walked_plain_stmt_ok(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *st);
/** Whether an `if` / `match` @p st must take the goto-machine walker rather
 * than the sync lowerer: it holds a park, a labelled jump out through a nested
 * loop, an escape the exit plan says leaves a `with Domain()`, or a
 * `d.cancel()` (the sync lowerer has no arm for one). Readers:
 * domain_branch_ok's IF arm and emit_async_branch's IF arm, which adds an
 * own break/continue (emit_async_if lowers any `if`); a `match` asks
 * cg_match_walks, the one predicate its gates and emitter share. */
bool stmt_needs_walker(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st);
/* True when the async walker lowers the `match` @p m as a goto machine
 * (emit_async_match) rather than through the sync lowerer: it parks or calls
 * a parking task, holds an escape that must join or leave through a nested
 * loop or a `d.cancel()` (stmt_needs_walker), or a break/continue for an
 * enclosing walked loop (block_has_own_loop_ctrl: the sync lowerer's C `break`
 * would bind no loop). Read by emit_async_branch's MATCH arm and by the MATCH
 * arms of async_branch_ok and domain_branch_ok, which must then ask
 * native_async_match_ok. */
bool cg_match_walks(const cg_t *cg, uint16_t mod, const velo_ast_node_t *m);
/* True when a goto-form match (emit_async_match, emit_gen_match) lowers a
 * subject of ctype @p st (a `T | None` subject's payload ctype,
 * cg_match_subject_ctype): emit_goto_match_arm_test has an arm test for it
 * (a CT_DICT_STRUCT one only composite-keyed, which cg_goto_match_arm_ok
 * asks). Read by native_async_match_ok and native_gen_match_ok. */
bool cg_goto_match_subject_ok(cg_ctype_t st);
/** The two arm rules a CONCRETE-STRUCT match subject (CT_STRUCT) adds to the
 *  ordinary struct-pattern gate, read by the sync match gate and by
 *  cg_goto_match_arm_ok so they cannot drift. A bare capture (`case it:`,
 *  a None subject included) or a refinement capture (`case Good as g:`, its
 *  guard spliced by the checker) binds the pointer whole: the checker typed
 *  it at the subject's own struct. */
bool cg_struct_capture_ok(const velo_ast_node_t *subject,
                          const velo_ast_node_t *pat);
/** Does @p pat (or every alternative of an or) name the concrete subject's own
 *  struct? A pattern of any other kind passes. A struct arm has no tag, so one
 *  naming a different struct would match every non-NULL subject (reachable
 *  only from a generic clone). */
bool cg_struct_arm_names_subject(const cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *subject,
                                 const velo_ast_node_t *pat);
/* True when @p arm of the goto-form match @p m has a pattern the arm test of
 * its subject's ctype lowers (a dead arm always does). Read by the same two
 * gates. */
bool cg_goto_match_arm_ok(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *m, const velo_ast_node_t *arm);
bool native_eu_pattern_ok(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *pat,
                          const velo_ast_node_t *errdecl);
bool cg_eu_pattern_names_error(const cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *pat,
                               const velo_ast_node_t *errdecl);

/* Defined in codegen_gate_pattern.c. */
bool range_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *call);

/* Defined in codegen_gate_tryprop.c. */
bool call_returns_void(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
bool cond_arm_ctype_ok(const cg_t *cg, const velo_ast_node_t *cond,
                       const velo_ast_node_t *arm);

#endif /* VELO_LANG_CODEGEN_GATE_INTERNAL_H */
