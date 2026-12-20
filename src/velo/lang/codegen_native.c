/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The per-declaration native gate: task_inst_is_native (with its in-progress
 * stack for recursive gates) and task_is_native, struct / enum nativeness.
 * Boundary-copy admissibility lives in codegen_native_boundary.c. Split out
 * of codegen.c; see that file's header for the family. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* The loop half of task_top_stmt_admits: a top-level for/while the
 * resumable-loop emitters lower (a recv-first loop, a coop loop, a plain
 * parking loop), whichever loop shape classify_async_stmt named -- the
 * shapes are the EMITTER's routing, these are the admissions, so every loop
 * shape asks all of them. */
static bool
task_top_loop_admits(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st)
{
    return (st->kind == VELO_AST_WHILE && while_is_recv_loop(cg, mod, st)) ||
           (st->kind == VELO_AST_WHILE &&
            native_coop_while_ok(cg, mod, st, /*in_domain=*/false)) ||
           (st->kind == VELO_AST_FOR &&
            native_coop_for_ok(cg, mod, st, /*in_domain=*/false)) ||
           ((st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR) &&
            native_park_loop_ok(cg, mod, st, /*in_domain=*/false));
}

/* the gate's half of the task body's TOP-LEVEL
 * statement dispatch, over the SAME classify_async_stmt shape
 * emit_native_async_run's walk switches on (codegen_async_run.c) -- one
 * classification both read, each `case` re-applying its context's own
 * rules (cg_stmt_shape_t's doc, codegen_gate_internal.h). NO `default:`, so a
 * new shape is a -Werror=switch compile error here and in the emitter at once.
 *
 * Returns whether @p st is at an admitted top-level PARK POSITION (a park or
 * a park-bearing construct the async walk lowers, vetted by its own gate),
 * not counting the call roots task_inst_is_native_impl ORs in ahead of it
 * (the ORDER is load-bearing: several admissions below record a decline
 * when they refuse, and a call root never asked them). Its pure twin over
 * the same shapes is task_top_stmt_is_container. */
static bool
task_top_stmt_admits(const cg_t *cg, uint16_t mod, const velo_ast_node_t *st,
                     cg_stmt_shape_t shape)
{
    switch (shape) {
    case CG_STMT_SLEEP:
    case CG_STMT_WITH_DOMAIN:
    case CG_STMT_SELECT:
    case CG_STMT_SOCKET_PARK_BIND:
    case CG_STMT_IO_PARK:
    case CG_STMT_SERVED_PARK:
    case CG_STMT_CHAN_SEND:
    case CG_STMT_CHAN_CLOSE:
    case CG_STMT_CHAN_REPLY:
        /* A park position by its shape alone. A select is futureless
         * (`readable`) — native_stmt_ok's SELECT arm in the body
         * walk refuses every select that waits on a future here; its arm
         * bodies are async_branch_ok's to judge (native_select_ok,
         * in_domain=false), exactly as an if's branches are. A socket-park
         * bind is accept / a socket read / a sock_write /
         * the AUTHORITATIVE tls_park_kind_of, each the
         * dedicated park position of its own emitter. A close(ch) is
         * non-parking but rides the async classification (the pool
         * machinery lives there); a reply(ch, v) likewise,
         * for the task's owed replies (native_stmt_ok's reply arm vetted
         * it). */
        return true;
    case CG_STMT_IF:
        return native_async_if_ok(cg, mod, st);
    case CG_STMT_BLOCK:
        /* The with-file desugar and a destructuring unpack: emit_async_branch
         * walks one in any context. */
        return async_branch_ok(cg, mod, st);
    case CG_STMT_AWAIT_EXPR:
        /* An await-bearing MATCH subject or ASSIGN right-hand side: admitted
         * here only as its AST kind would be (the emitter routes it the
         * same way); a print() holding an await declines outside a Domain. */
        if (st->kind == VELO_AST_MATCH) {
            return native_async_match_ok(cg, mod, st, /*in_domain=*/false);
        }
        return stmt_is_socket_park_bind(cg, mod, st) ||
               recv_bind_ok(cg, mod, st);
    case CG_STMT_MATCH:
        return native_async_match_ok(cg, mod, st, /*in_domain=*/false);
    case CG_STMT_LOOP_COOP:
    case CG_STMT_LOOP_RECV:
    case CG_STMT_LOOP_PARK:
        return task_top_loop_admits(cg, mod, st);
    case CG_STMT_SPAWN_BIND:
        /* A bare `spawn` statement (a bound one is a Domain-body shape). */
        return st->kind == VELO_AST_EXPR_STMT;
    case CG_STMT_RECV_BIND:
        /* A STANDALONE recv at the top level: one park, the recv-loop emitter
         * with no loop around it. Vetted by the same recv_bind_ok the loop's
         * first statement goes through. */
        return recv_bind_ok(cg, mod, st);
    case CG_STMT_RECV_DISCARD:
        /* A bare, DISCARDED recv at the top level — the bind
         * arm's own twin, vetted by recv_discard_ok. */
        return recv_discard_ok(cg, mod, st);
    case CG_STMT_PLAIN:
        /* A loop no resumable shape claimed, or a send of another arity --
         * both admitted. */
        if (st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR) {
            return task_top_loop_admits(cg, mod, st);
        }
        return st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
               chan_call_named(st->a, "send", 4);
    case CG_STMT_PASS:
    case CG_STMT_BREAK_CONTINUE:
    case CG_STMT_CANCEL:
    case CG_STMT_RETURN:
    case CG_STMT_FAIL:
    case CG_STMT_TRYPROP_ROOT:
    case CG_STMT_COMPOUND_AWAIT:
    case CG_STMT_AWAIT_BIND:
    case CG_STMT_ASYNC_CALL_BIND:
    case CG_STMT_COMPLEX_NONE_CALL:
    case CG_STMT_HOISTED_CALL_DISCARD:
        /* Not a park position of its own: admitted (if at all) as a call
         * root, which the caller ORs in. */
        return false;
    }
    return false;
}

/* Is @p st, of classify_async_stmt shape @p shape, a top-level construct
 * whose body ANOTHER gate judges -- a `with` (its own body walk, then
 * domain_branch_ok), and an if / match / loop / futureless select
 * (async_branch_ok)?
 * Such a construct is exempt from task_inst_is_native_impl's async-callee
 * root rule. Pure
 * (no admission runs), so the caller may ask it before its own declines;
 * task_top_stmt_admits is its admitting twin over the same switch. */
static bool
task_top_stmt_is_container(const velo_ast_node_t *st, cg_stmt_shape_t shape)
{
    switch (shape) {
    case CG_STMT_WITH_DOMAIN:
    case CG_STMT_SELECT:
    case CG_STMT_IF:
    case CG_STMT_MATCH:
    case CG_STMT_LOOP_COOP:
    case CG_STMT_LOOP_RECV:
    case CG_STMT_LOOP_PARK:
    case CG_STMT_BLOCK:
        return true;
    case CG_STMT_AWAIT_EXPR:
        /* an await-bearing MATCH subject, or an ASSIGN */
        return st->kind == VELO_AST_MATCH;
    case CG_STMT_PLAIN:
        /* a loop no resumable shape claimed */
        return st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR;
    case CG_STMT_PASS:
    case CG_STMT_BREAK_CONTINUE:
    case CG_STMT_SLEEP:
    case CG_STMT_CANCEL:
    case CG_STMT_RETURN:
    case CG_STMT_FAIL:
    case CG_STMT_TRYPROP_ROOT:
    case CG_STMT_SOCKET_PARK_BIND:
    case CG_STMT_COMPOUND_AWAIT:
    case CG_STMT_SPAWN_BIND:
    case CG_STMT_AWAIT_BIND:
    case CG_STMT_ASYNC_CALL_BIND:
    case CG_STMT_RECV_BIND:
    case CG_STMT_RECV_DISCARD:
    case CG_STMT_COMPLEX_NONE_CALL:
    case CG_STMT_HOISTED_CALL_DISCARD:
    case CG_STMT_IO_PARK:
    case CG_STMT_SERVED_PARK:
    case CG_STMT_CHAN_SEND:
    case CG_STMT_CHAN_REPLY:
    case CG_STMT_CHAN_CLOSE:
        return false;
    }
    return false;
}

/* Every param + the return type is a native type (int/float/bool or a struct),
 * and every body statement is native, under the currently-active generic
 * substitution (g_tsubst). A default is materialised at each omitting call
 * site, and a keyword-only param is positional once the checker has bound
 * the keywords; `*args` / `**kwargs` need a slot-storable element type. */
static bool
task_inst_is_native_impl(const cg_t *cg, uint16_t mod,
                         const velo_ast_node_t *task)
{
    /* A boundary-copyable SUM (CT_SUM) or PROTOCOL (CT_PROTOCOL) return is
     * supported: the return emitter widens a concrete struct into the
     * {tag, obj} velo_cgproto the signature expects (lower_native_expr_to with
     * the return ctype), and the awaited result is deep-copied into a region
     * the child owns (adopted by the owner on await) at the fulfill
     * (velo_cgproto_copy). A NON-copyable sum/protocol
     * return lowers for a plain-called task and declines for a child. */
    /* `set_priority(band)` lowers to velo_task_set_priority(velo__self, …), so
     * it needs the RUN_FN's `velo__self`, and a task whose BODY is emitted
     * into a plain C function has none to hand it. (A spawned-but-sync task
     * does get a trivial run_fn — but its body lives in the plain function
     * that run_fn calls, so the distinction is where the BODY lands, not
     * whether a header exists anywhere.) Checked once here rather than at the
     * statement gate, which has no task in scope. The VM can do it in such a
     * task (a helper call is a frame inside the caller's task), so this is a
     * DECLINE and not a compile error — the safe half of that difference.
     *
     * `main` is the exception the predicate cannot state: it is not async, so
     * it "emits a plain fn", but its body is ALSO emitted into the entry
     * run_fn, where velo__self exists. */
    if (task->b != NULL && node_has_set_priority(task->b) &&
        task_emits_plain_fn(cg, task) && !is_entry_task(cg, task)) {
        return CG_DECLINE(task,
                          "set_priority needs the run_fn's task header, and "
                          "this task or method has its body emitted into a "
                          "plain C function");
    }
    if (task->b != NULL && node_has_misplaced_fault_view(task->b)) {
        return CG_DECLINE(task, "an `await h ! TaskFault` lowers natively "
                                "only as a binding's whole right side "
                                "(`r = await h ! TaskFault`)");
    }
    cg_ctype_t rt = task_ret_ctype(cg, task);
    /* CT_VOID (a None/result-less return) is native — the run_fn returns the
     * scheduler status and carries no velo__result.
     *
     * THREE SEPARATE RULES, EACH NAMED. An unannotated `&&` chain is the
     * shape a gate must never have: a task refused there would decline with
     * NOTHING above the enclosing "task does not lower", and
     * `--why-not-native` could not name the rule. A `return false` in a
     * gate carries CG_DECLINE; so does an `ok =` that can clear. */
    bool ok = true;
    if (!ct_is_native(rt) && rt != CT_VOID) {
        ok = CG_DECLINE(task, "the return type is not a native ctype");
    }
    const char *ret_fn_why =
        ok && rt == CT_FUNC
            ? fn_type_decline(cg, task_ret_type(task),
                              "the return type is a function type that does "
                              "not lower natively (a None / fallible / "
                              "non-native position)")
            : NULL;
    if (ret_fn_why != NULL) {
        /* ct_is_native(CT_FUNC) is per KIND; the signature decides:
         * a `-> (int) -> None` return has no typedef to spell. */
        ok = CG_DECLINE(task, ret_fn_why);
    }
    /* Only a child task's (spawned, or a sync-called async callee) result
     * CROSSES a boundary (deep-copied at the fulfill); a plain call returns the
     * {tag, obj} cell within one task's arena and needs no copy. */
    if (ok && (rt == CT_SUM || rt == CT_PROTOCOL) &&
        task_is_child_shape(cg, task) &&
        !task_ret_cgproto_crosses_boundary_ok(cg, task) &&
        !task_ret_refused_at_await(cg, task)) {
        ok = CG_DECLINE(task, "a child task's (spawned or sync-called "
                              "async) sum/protocol return is not "
                              "boundary-copyable");
    }
    /* One C variable is declared per local NAME, typed from that name's FIRST
     * binding (native_local_type / scan_block_for_binding). velo allows a name
     * to be re-bound at a different type — `for n in ps` over a list of structs
     * and then `mut n: int = 5` — and the second binding then assigns through a
     * variable declared at the first's type. That does not merely look wrong:
     * it emits C that DOES NOT COMPILE (`n = 5` against a `struct P *n`), while
     * the VM runs the program, so only the C compiler would object. Refuse it
     * here instead: a decline is a contract this backend already has, a
     * native-lowering hole is not.
     *
     * Representing it properly needs a C name per (name, ctype) and per-use
     * resolution, which the flat one-declaration-per-name model cannot express
     * — which a C AST that allocates names rather than emitting them
     * provides. */
    if (ok) {
        local_set_t names = {0};
        collect_locals(cg, mod, task->b, &names);
        /* A SYNC body allocates a C variable per (name, identity) — see the
         * name-allocation engine above, including a match-arm CAPTURE's
         * store site — so an incompatible rebinding does not
         * decline; only the allocator's documented residue does (a
         * comprehension rebind). An ASYNC body persists its locals in the
         * task struct, which keeps one MEMBER per (name, identity), match
         * captures included: only the frame's own residue declines
         * (cg_frame_local_ok -- too many identities, or a read whose stamp
         * names none; every park bind writes its own member). */
        bool async_body = task_is_async_eff(cg, mod, task);
        for (size_t i = 0; i < names.count && ok; i++) {
            uint32_t nlen = (uint32_t)strlen(names.names[i]);
            if (async_body) {
                /* The frame predicate names its own reason. */
                ok = cg_frame_local_ok(cg, mod, task, /*gen=*/false,
                                       names.names[i], nlen);
            }
            /* A `__str__` that is a state machine only for its reply is also
             * emitted as a plain symbol (str_render_reply_only). */
            if (ok && (!async_body || str_render_reply_only(cg, task)) &&
                local_sync_alloc_unsupported(cg, task, names.names[i], nlen)) {
                ok = CG_DECLINE(task, "a local name is rebound at another "
                                      "ctype through a comprehension (a "
                                      "sync body)");
            }
        }
        local_set_free(&names);
    }
    const char *fn_why = NULL;
    for (size_t i = 0; ok && i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        fn_why =
            param_ctype(cg, p) == CT_FUNC
                ? fn_type_decline(cg, p->rtype,
                                  "a parameter's function type does not lower "
                                  "natively (a None / fallible / non-native "
                                  "position)")
                : NULL;
        if (p->aux == VELO_AST_PARAM_VARARG ||
            p->aux == VELO_AST_PARAM_KWARGS) {
            /* `*args: T` -> List[T], `**kwargs: T` -> Dict[str,T]: any
             * slot-storable element/value (int/bool/enum/float, or a by-pointer
             * native type stored as its pointer). An unannotated *args /
             * **kwargs (p->a == NULL) has no element type, so it isn't native.
             */
            if (p->a == NULL || !ct_slot_storable(annotation_ctype(cg, p->a))) {
                ok = CG_DECLINE(task, "*args/**kwargs has no slot-storable "
                                      "element type");
            }
        } else if (fn_why != NULL) {
            /* Per SIGNATURE, not per kind: an unused
             * `f: (int) -> None` parameter still spells its C type. */
            ok = CG_DECLINE(task, fn_why);
        } else if (p->aux != VELO_AST_PARAM_NORMAL ||
                   !ct_is_native(param_ctype(cg, p)) ||
                   (p->b != NULL && !native_expr_ok(cg, mod, p->b))) {
            /* Otherwise a plain param, optionally with a native DEFAULT value
             * (b), materialised at each omitting call site. A keyword-only
             * param (op STAR) is one too: the checker binds every keyword
             * argument to its position, so a call site is positional here. */
            ok = CG_DECLINE(task, "param type not native (or a non-native "
                                  "default)");
        }
    }
    /* HOISTED so both the body walk right below AND the top-level-park loop
     * after it share one answer: native_block_ok(task->b) recurses through
     * native_stmt_ok for EVERY statement kind (its own WHILE/FOR/IF cases, not
     * just the top-level-park loop's). (one task_is_async_eff per gate is
     * enough.) */
    bool async_eff = task_is_async_eff(cg, mod, task);
    if (ok && !native_block_ok(cg, mod, task->b)) {
        ok = CG_DECLINE(task, "a body statement does not lower");
    }
    /* A generator body cannot park — the CHECKER rejects every wait in one,
     * through a call too (tc_check_generator_waits). So this is a
     * BELT, unreachable from a checked program: should the checker ever miss
     * a park, decline rather than walk a generator body (its YIELDs) through
     * the async walkers, which assert on a statement kind they were never
     * taught (classify_async_stmt) — an emitter abort on a checked program. */
    if (ok && node_has_unhoisted_file_read(cg, task->b)) {
        ok = CG_DECLINE(task, "a File read the park hoist did not order");
    }
    if (ok && cg->native_has_pipe && node_has_stray_pipe_io(cg, mod, task->b)) {
        ok = CG_DECLINE(task, "a print or File operation outside a park "
                              "position under the pipe latch");
    }
    /* The render walker and the set and dict hooks call a dunder as a plain
     * function; under the pipe latch its print would have nowhere to park.
     * `__next__` is reached only by an ordinary call (the checker's `for`
     * desugar), which parks as any method call does. */
    if (ok && async_eff && cg->native_has_pipe && task->text_len > 2 &&
        task->text[0] == '_' && task->text[1] == '_' &&
        !(task->text_len == 8 && memcmp(task->text, "__next__", 8) == 0)) {
        ok = CG_DECLINE(task, "a dunder that prints or does File I/O in a "
                              "program with a pipe");
    }
    if (ok && async_eff && task->is_generator) {
        /* Checker twin: typecheck_decl_task.c gen_body_reject_parks and
         * typecheck_defer.c:842 ("a generator body cannot suspend"). */
        /* Under the pipe latch a print is a park the checker allows: the VM
         * runs this body and faults at a full pipe (docs/task-stdio-design.md).
         */
        ok =
            cg->native_has_pipe
                ? CG_DECLINE(task, "a generator body that prints or does "
                                   "File I/O in a program with a pipe")
                : CG_CHECKER_BELT(task, "a generator body that parks (checker: "
                                        "gen_body_reject_parks)");
    }
    /* An async task lowers to a state machine whose park points (sleep / Domain
     * join) must be TOP-LEVEL body statements — the state split is not threaded
     * through if/while/for/match yet. Reject an async construct nested in
     * control flow (it stays boxed). */
    if (ok && async_eff) {
        /* task_is_async_eff (codegen_classify.c) returns false outright for a
         * body-less decl, so async_eff true already implies task->b != NULL —
         * true by construction, not merely by convention, but not something a
         * static analyzer can see across the call: it flagged the
         * `task->b->items` dereference below as a possible null deref until
         * this said so locally. */
        assert(task->b != NULL);
        for (size_t i = 0; i < task->b->items.count; i++) {
            const velo_ast_node_t *st = task->b->items.items[i];
            /* A sync-call-to-async call is admitted at a ROOT (a LET/ASSIGN
             * here or in a WITH body) — and, since CPLX-LOOP-ROOT, inside a
             * loop/if/match BODY, where the container's own gate judges it
             * (async_branch_ok / domain_branch_ok carry the call arm, and
             * every dispatch/count site keys on node_has_async_or_call, so
             * an admitted call cannot route through the SYNC path —
             * the broken-C class the blanket decline below fences). The
             * blanket decline below remains for every position no gate
             * owns: a nested EXPRESSION call. */
            /* a whole-statement `!` over a PARK BUILTIN
             * (`sock_read(...) !`) needs no nursery, so the caller-side
             * Domain fence below does not apply to it; one over a parking
             * velo task is a call root and does (stmt_is_async_call_root). */
            const velo_ast_node_t *tp_park =
                stmt_tryprop_park_prop(cg, mod, st);
            bool call_root =
                (tp_park != NULL &&
                 !node_is_async_user_call(cg, mod, tp_park->a)) ||
                stmt_is_async_call_root(cg, mod, st) ||
                /* GIR1: a BARE `-> None` complex call is a root park of its
                 * own — dispatch + await-discard (the mainloop shape). */
                stmt_is_complex_none_call(cg, mod, st);
            /* A WITH's own body walk below owns the judgment, and containers
             * INSIDE it ride the Domain's nursery through domain_branch_ok. */
            cg_stmt_shape_t shape = classify_async_stmt(cg, mod, st);
            bool gate_owned_container = task_top_stmt_is_container(st, shape);
            if (!call_root && !gate_owned_container &&
                node_has_async_call(cg, mod, st)) {
                ok = CG_DECLINE(
                    task,
                    "an async-callee call outside the admitted root position");
                break;
            }
            /* Inside a WITH body the same rule, with the same container
             * exemption: a LET/ASSIGN at the body's immediate level is the
             * branch emitter's call arm; a loop/if/match is judged by
             * domain_branch_ok's arms (keyed on node_has_async_or_call
             * since CPLX-LOOP-ROOT), a select's arms by native_select_ok's
             * arm-body gate; everything else containing a call declines
             * here — a nested expression. */
            if (st->kind == VELO_AST_WITH && st->b != NULL) {
                for (size_t k = 0; k < st->b->items.count; k++) {
                    const velo_ast_node_t *ds = st->b->items.items[k];
                    bool ds_root = ((ds->kind == VELO_AST_LET ||
                                     ds->kind == VELO_AST_ASSIGN) &&
                                    async_call_bind_type_ok(cg, mod, ds) &&
                                    call_to_async_ok(cg, mod, ds->b)) ||
                                   stmt_is_complex_none_call(cg, mod, ds) ||
                                   /* a bare discarded `f(...)`
                                    * statement directly in a Domain body is a
                                    * root too — the twin of the LET/ASSIGN
                                    * term just above, missing here left
                                    * `with Domain(): slow(4)` declined as "an
                                    * async call nested inside a Domain-body
                                    * branch" even though domain_branch_ok's
                                    * own EXPR_STMT arm already admits it. */
                                   /* and a `return f(...)`
                                    * directly in the body (hoisted). */
                                   ((ds->kind == VELO_AST_EXPR_STMT ||
                                     ds->kind == VELO_AST_RETURN) &&
                                    hoisted_async_call_ok(cg, mod, ds)) ||
                                   /* a whole-statement `!` over
                                    * a parking operand, hoisted. */
                                   stmt_tryprop_park_prop(cg, mod, ds) != NULL;
                    bool ds_container = ds->kind == VELO_AST_WHILE ||
                                        ds->kind == VELO_AST_FOR ||
                                        ds->kind == VELO_AST_IF ||
                                        ds->kind == VELO_AST_MATCH ||
                                        ds->kind == VELO_AST_SELECT;
                    if (!ds_root && !ds_container &&
                        node_has_async_call(cg, mod, ds)) {
                        ok = CG_DECLINE(
                            task,
                            "an async call nested inside a Domain-body branch");
                        break;
                    }
                }
                if (!ok) {
                    break;
                }
            }
            /* the call roots first (their own terms are pure),
             * then the shape's own park admission -- task_top_stmt_admits,
             * the same classification emit_native_async_run's walk reads. */
            bool top_level_park =
                call_root || task_top_stmt_admits(cg, mod, st, shape);
            if (!top_level_park && node_has_async_or_call(cg, mod, st)) {
                /* node_has_async_or_call, NOT node_has_async: a container
                 * whose only park source is an async-callee call and whose
                 * gate REFUSED it must decline here — under the syntactic
                 * predicate alone it fell through to the sync lowering and
                 * emitted calls to symbols that do not exist
                 * (CPLX-LOOP-ROOT's probe, the implicit-declaration class).
                 * (A LAZY generator pull whose consumer body parks is a
                 * park loop: native_park_loop_ok's
                 * lazy arm, which names its own refusals.) */
                ok = CG_DECLINE(
                    task,
                    "an async construct not at a top-level park position");
                break;
            }
        }
        /* The emitted resume dispatch is one switch with a case per state;
         * C11's minimum translation limit for that is 1023 case labels
         * (5.2.4.1). A task needing more resume states stays boxed. */
        if (ok &&
            native_async_state_count(cg, mod, task) > VELO_CG_MAX_TASK_STATES) {
            ok = CG_DECLINE(task,
                            "more resume states than the C11 case-label limit");
        }
        /* A *spawned* task is a child: it may only park (sleep/recv/socket),
         * never itself open a Domain / spawn (nested nurseries aren't lowered).
         * A non-spawned Domain owner (e.g. a task whose only use is reflection)
         * is fine — it emits but is never instantiated. */
        if (ok && task_is_child_shape(cg, task)) {
            /* A child MAY open a Domain of its own (the struct, terminate and
             * spawn-site emitters carry the owner and child axes
             * independently), and it MAY ALSO be an implicit owner — a sync
             * call to an async task at its own top level, which is what a call
             * CHAIN (A->B->C) is.
             *
             * An implicit owner is an owner shape (task_has_async_call_root),
             * and owner-ness and child-ness are independent axes, so there is
             * no nested-nursery decline for an implicit spawn: a 3-deep chain,
             * a 4-deep chain and a by-ref (str) chain all lower.
             *
             * An EXPLICIT `spawn` at a child's top level keeps its decline,
             * and it is UNREACHABLE — but for a checker rule, not for name
             * scoping: `spawn is only allowed inside a
             * Domain block` (verify in one command by writing one outside a
             * Domain), and a spawn inside a `with` body is not a top-level item
             * of task->b anyway. The arm stays as the defence that says so
             * rather than resting on either fact silently. */
            for (size_t i = 0; ok && i < task->b->items.count; i++) {
                const velo_ast_node_t *st = task->b->items.items[i];
                if (st->kind == VELO_AST_EXPR_STMT && st->a != NULL &&
                    st->a->kind == VELO_AST_SPAWN) {
                    /* Checker twin: typecheck_expr.c:2384 ("spawn is only
                     * allowed inside a Domain block"). */
                    ok = CG_CHECKER_BELT(task, "a spawned child spawns at its "
                                               "own top level (checker: spawn "
                                               "outside a Domain)");
                    break;
                }
            }
        }
    }
    return ok;
}

/* The IN-PROGRESS set for task_is_native's own recursion (the cycle is
 * ADMITTED). task_is_native -> task_inst_is_native_impl -> ... ->
 * async_callee_fences_ok -> task_is_native can reach the SAME declaration again
 * through a sync-call cycle: a Domain-opening callee that sync-calls itself
 * (directly, or through a chain of two or more such callees), a plain
 * non-Domain task that sync-calls itself, or a struct that implements a
 * protocol and dispatches through that SAME protocol inside its implementing
 * method (`http`'s `Router.handle` calling `r.h.handle(req)` over a
 * `List[Route]`, Router itself a `Handler`), once ANY satisfier parks. With no
 * guard, the second entry re-runs the WHOLE gate, which calls the callee again,
 * forever (a stack overflow).
 *
 * THE RE-ENTRY IS ADMITTED, NOT DECLINED (DEC-207-10 (a)). A cyclic
 * sync-call-to-async dependency has an admissible reading: a sync-call-to-async
 * lowers to a HIDDEN SPAWN of the callee's state machine plus an await, and a
 * task whose run_fn spawns a child of its OWN task type is ordinary C — the
 * struct is complete before its run_fn is emitted, every hop allocates a fresh
 * child (region, futures, arena) exactly as an acyclic chain does, and the
 * recursion terminates when the PROGRAM's does (the VM runs the same recursion
 * as a stack of frames); the `native_sync_call_*_recursive_*` shapes (self,
 * mutual, three-deep, via-helper, non-Domain) pin it. So a declaration found IN
 * PROGRESS further up this same stack answers "lowers" PROVISIONALLY — the
 * coinductive reading: whatever disqualifies it is found by the frame that is
 * already walking its body, and that frame's verdict is the one every caller
 * ends up reading.
 *
 * WHAT MAKES THE PROVISIONAL ANSWER SOUND is the memo discipline below
 * (cg->spawn_graph->native_verdict): a verdict computed while
 * the frame LEANED ON a provisional answer is NOT cached. Each frame tracks
 * the lowest stack index any in-progress answer it (transitively) consumed
 * came from — Tarjan's lowlink, nothing more — and caches its verdict only
 * when that index is not below its own, i.e. when it is the ROOT of the
 * strongly connected component it just finished (or outside any cycle).
 * Everything else in the component is re-derived on its next query, by
 * which time the root's verdict IS cached and the re-derivation reads a
 * final answer instead of a provisional one. Two cases, both consistent:
 *   - the root lowers: a member re-deriving reads "root lowers" (cached)
 *     exactly as the provisional answer said, so its verdict is unchanged;
 *   - the root does NOT lower (any other fence in the component fired): a
 *     member re-deriving reads "root does not lower" and CASCADES to false
 *     through the ordinary "callee does not lower" decline — the one case
 *     a cached provisional "true" would have poisoned, which is why it is
 *     never cached.
 * A frame that consumed a provisional answer is cached TENTATIVELY
 * (cg_spawn_graph_t's native_tent_* arrays), tagged with the frame it
 * leaned on — Tarjan's lowlink again — and every later query inside that
 * still-open frame reuses the tentative verdict (folding its own lowlink
 * down to the tag's frame, so the reader is tentative too). A plain
 * "uncached until the root is final" rule would be exponential for a
 * dense cycle: with two call sites per member, each member is re-derived once
 * per site, 7.9 s at ten members and a timeout at fourteen. With the tentative
 * memo every member is derived once per root frame, and the promotion rule
 * below makes the result exact. THE GATE IS MONOTONE, which is what makes
 * promotion sound: a provisional answer is "true", the most optimistic
 * value a frame can read, so a verdict computed FALSE under it is false
 * under the real answer too, whatever that turns out to be; only a
 * tentative TRUE can be wrong, and only when a frame it leaned on ends
 * false — the ROOT closing false drops the trues tagged to it, and a
 * NON-ROOT frame closing false drops the trues tagged to it too (its
 * falses are promoted to final on the same monotonicity).
 *
 * This is deliberately a VISITED-SET, not a depth counter — the same
 * argument as task_is_async_eff, which reads an O(1) whole-program
 * reachability closure rather than spending a call-graph depth budget
 * (cg_async_eff_build): a depth
 * bound would also cap genuinely ACYCLIC sync-call-to-async chains, which
 * this backend already admits several levels deep (a 3-deep and a 4-deep
 * chain are both pinned as lowering). A cycle is not "too
 * deep" at any depth — it is the same declaration reappearing on the gate's
 * own call stack — so the right test is membership, not a counter, and it
 * never misjudges an acyclic chain of any length up to the array's size.
 *
 * A bounded array rather than a linked list: nothing here runs concurrently
 * (this file's compile path is single-threaded per program, the same posture
 * g_cg_decline_decl relies on), and the depth is bounded by the number of
 * DISTINCT declarations a real call chain can pass through, far under the
 * cap below. */
#define VELO_CG_MAX_NATIVE_GATE_DEPTH 512
static const velo_ast_node_t
    *g_cg_native_gate_stack[VELO_CG_MAX_NATIVE_GATE_DEPTH];
static int g_cg_native_gate_depth;
/* The lowest stack index a PROVISIONAL answer consumed by the frame
 * currently computing (or any frame nested in it) came from; the frame's own
 * index when none was — Tarjan's lowlink (see the doc above). Reset by each
 * frame on entry, folded into the enclosing frame's on exit. */
static int g_cg_native_gate_lowlink;
/* The epoch each open stack frame was pushed with (parallel to
 * g_cg_native_gate_stack), and the next epoch to mint — never 0, which is
 * the native_tent_epoch "no entry" value. */
static uint32_t g_cg_native_gate_epoch[VELO_CG_MAX_NATIVE_GATE_DEPTH];
static uint32_t g_cg_native_gate_epoch_next = 1;

/* The stack index at which @p task is already being gated further up THIS
 * SAME call stack, or -1. See the cycle-guard comment on
 * g_cg_native_gate_stack above. */
static int
cg_native_gate_in_progress(const velo_ast_node_t *task)
{
    for (int i = 0; i < g_cg_native_gate_depth; i++) {
        if (g_cg_native_gate_stack[i] == task) {
            return i;
        }
    }
    return -1;
}

/* DEBUG CROSS-CHECK for the live-tentative counter: when the
 * counter says no tentative entry is live, none may carry @p epoch. Run on
 * small graphs only, so a big generated program still scales in Debug. */
static void
tent_scan_check(const cg_spawn_graph_t *g, uint32_t epoch)
{
#ifndef NDEBUG
    if (g->native_tent_live == 0 && g->count <= 256) {
        for (size_t j = 0; j < g->count; j++) {
            assert(g->native_tent_epoch[j] != epoch);
        }
    }
#else
    (void)g;
    (void)epoch;
#endif
}

/* task_inst_is_native_impl, wrapped so every decline raised anywhere below it
 * is named after THIS declaration (see g_cg_decline_decl), and so the result
 * is MEMOIZED per declaration (cg->spawn_graph->native_verdict).
 *
 * A WRAPPER RATHER THAN A SAVE/RESTORE PAIR AROUND THE BODY: the body has five
 * returns, so an inline pair is five chances to leak the wrong name into the
 * next declaration's declines — a debug-output bug that no test would catch,
 * since the trace is off unless --why-not-native asked for it. One entry, one
 * exit, nothing to keep in step. Saved and restored (not just cleared) because
 * gating NESTS: a spawn's callee or a struct method is checked while its caller
 * is, and the inner check must not rename the outer one's declines.
 *
 * THE CYCLE CHECK RUNS FIRST, before either push AND before the memo read: a
 * decl found in progress answers PROVISIONALLY (true — see
 * g_cg_native_gate_stack's doc for why that is the admissible reading and
 * what keeps it sound), records how far up the stack it found itself
 * (g_cg_native_gate_lowlink), and returns without ever calling the impl,
 * entering the stack, touching the decline-scope name, or reading the memo.
 *
 * WHY MEMOIZING STAYS SOUND — keyed on (decl, in-progress==false, lowlink
 * not below the frame's own index): the in-progress check above is untouched
 * by the memo (a decl can never be simultaneously "in progress" and
 * "cached" — caching happens strictly after its OWN impl call returns and
 * it is popped, so the two states never overlap), and the cache is written
 * ONLY for a frame whose computation consumed no provisional answer from
 * below its own index — a frame OUTSIDE any cycle (an ordinary well-founded
 * recursion over already-resolved callee verdicts: referential transparency,
 * safe on that alone — D's impl() reads nothing that varies with the ambient
 * call stack: not mod (task_is_native's one caller always passes
 * task->mod_id), not g_tsubst (every path here runs with it UNBOUND, the
 * spawn-graph build asserts it — tsubst_assert_unbound — and the one gate
 * that checks a GENERIC struct's methods asserts !multi first)), or the ROOT
 * of the component it closes (whose verdict is what every provisional answer
 * inside stood for). A member that DID lean on a provisional answer gets a
 * TENTATIVE entry instead (g_cg_native_gate_stack's doc has the cost
 * story), with this lifecycle:
 *   - TAG: a frame closing with lowlink < its own index stores its verdict
 *     tagged with the EPOCH of the stack frame at lowlink (every push mints
 *     a fresh epoch, so a popped-and-reused stack slot can never match);
 *   - READ: a memo read accepts a tentative entry only while the stack slot
 *     it names still holds that epoch, and folds the reader's lowlink down
 *     to that slot — the reader is now tentative on the same frame;
 *   - RE-TAG: a NON-root frame closing TRUE re-tags every entry tagged
 *     with its own epoch to its lowlink frame's epoch (they depended on
 *     this frame, which now depends on that one); closing FALSE it drops
 *     the tentative trues tagged to it (they assumed it lowers) and
 *     finalizes the falses;
 *   - PROMOTE: a ROOT frame closing promotes every entry tagged with its
 *     epoch — all of them to final when the root lowers; only the FALSE
 *     ones when it does not (monotonicity: a false computed under the
 *     optimistic provisional "true" stays false), the true ones dropped and
 *     re-derived later against the root's final verdict.
 * Every tag is promoted or re-tagged when its frame closes, so no stale
 * tag survives a frame; the epoch check on read is the belt. The two-case
 * consistency argument in g_cg_native_gate_stack's doc is what the
 * promotion rule encodes.
 *
 * WITHOUT THIS, A CHAIN main -> f1 -> ... -> fn -> g (the only construct that
 * parks) is exponential in n: every top-level program_is_native entry for
 * f_i re-derives f_i's WHOLE downstream chain from scratch, and the
 * per-statement walk inside a single such derivation independently asks
 * "does this callee lower" from more than one predicate (stmt_is_async_call_
 * root via native_block_ok's own statement walk, AND again via task_has_
 * async_call_root / task_is_owner_shape's separate walk of the same body) —
 * MEASURED (a counting build) at 466030 task_inst_is_native
 * calls / 1.77s wall for n=8 vs 1864131 calls / 7.10s for n=9 (~4x per added
 * hop, matching the issue's own 1.8s/6.8s). With the memo: O(1)-after-a-
 * linear-index read on a cache hit, so the whole program is gated once per
 * declaration; n=50 (~50x the graph of n=9) is still sub-40ms (see the
 * commit message for the full before/after table).
 *
 * THE DECLINE TRACE (--why-not-native) STAYS COMPLETE, not merely silent: a
 * cache hit skips no CG_DECLINE call that would otherwise print a NEW piece
 * of information. task_inst_is_native_impl's own reasons (e.g. "the return
 * type is not a native ctype") are attributed to `task` directly wherever
 * they fire — never to whichever caller happened to trigger the computation
 * — so the first computation's trace line names the right declaration
 * regardless of which query context reached it first (the same referential-
 * transparency argument above). A cache HIT prints nothing new for that
 * specific reason, but every CALLER-side decline (`"...: callee does not
 * lower"` at async_callee_fences_ok's own CG_DECLINE, and its siblings) still
 * fires fresh at every call site that asks, using the now-cached boolean —
 * so the trace still names every caller a decline affects, just without
 * reprinting the callee's own reason once per redundant re-derivation (which
 * was noise, not signal: the pre-memo trace already printed the identical
 * line once per query site, not once per DISTINCT reason). A provisional
 * answer prints nothing either — the frame it stands for prints its own
 * reasons when it closes. */
static bool
task_inst_is_native(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task)
{
    int in_progress_at = cg_native_gate_in_progress(task);
    if (in_progress_at >= 0) {
        if (in_progress_at < g_cg_native_gate_lowlink) {
            g_cg_native_gate_lowlink = in_progress_at;
        }
        return true; /* provisional: g_cg_native_gate_stack's doc */
    }
    /* g is never NULL here, the same way task_is_async_eff's own read of it
     * is not: emit_program calls cg_spawn_graph_build (which unconditionally
     * publishes a non-NULL cg->spawn_graph, even on the zero-declarations
     * early-out) before any gate — this function included — can run. Assert
     * rather than tolerate, so a future call path that reaches this gate
     * before the graph exists is loud rather than merely losing the memo's
     * speedup silently. */
    cg_spawn_graph_t *g = cg->spawn_graph;
    assert(g != NULL && "spawn graph read before it was built");
    int gidx = spawn_graph_index(g, task);
    if (gidx >= 0 && g->native_verdict[gidx] != 0) {
        return g->native_verdict[gidx] == 2;
    }
    if (gidx >= 0 && g->native_tent_epoch[gidx] != 0) {
        int ti = g->native_tent_index[gidx];
        if (ti >= 0 && ti < g_cg_native_gate_depth &&
            g_cg_native_gate_epoch[ti] == g->native_tent_epoch[gidx]) {
            /* READ (doc above): the frame this verdict leans on is still
             * open, so the verdict is reusable and this reader leans on
             * that frame too. */
            if (ti < g_cg_native_gate_lowlink) {
                g_cg_native_gate_lowlink = ti;
            }
            return g->native_tent_ok[gidx] != 0;
        }
        g->native_tent_epoch[gidx] = 0; /* stale: unreachable by the
                                         * lifecycle, dropped if ever seen */
        g->native_tent_live--;
    }
    /* assert, not a silent truncation: VELO_CG_MAX_NATIVE_GATE_DEPTH is sized
     * far past any real acyclic call chain, and the cycle check above already
     * catches every CYCLIC one at any depth — so hitting the cap means the
     * cap itself needs raising, not that this decl should silently stop being
     * tracked (which would reopen the crash for a cycle deeper than the
     * cap). */
    assert(g_cg_native_gate_depth < VELO_CG_MAX_NATIVE_GATE_DEPTH);
    const velo_ast_node_t *saved = cg_decline_scope_push(task);
    int my_index = g_cg_native_gate_depth;
    assert(my_index >= 0); /* the stack depth: pushes and pops pair up */
    uint32_t my_epoch = g_cg_native_gate_epoch_next++;
    int saved_lowlink = g_cg_native_gate_lowlink;
    g_cg_native_gate_lowlink = my_index;
    g_cg_native_gate_epoch[my_index] = my_epoch;
    g_cg_native_gate_stack[g_cg_native_gate_depth++] = task;
    bool ok = task_inst_is_native_impl(cg, mod, task);
    g_cg_native_gate_depth--;
    cg_decline_scope_pop(saved);
    /* Final iff no provisional answer from BELOW this frame was consumed
     * (lowlink == my_index: this frame is its component's root, or is in no
     * cycle at all); TENTATIVE otherwise, tagged with the frame it leans on
     * (the lifecycle in the doc above). Stored AFTER the pop, keyed on
     * (decl, in-progress==false): `task` is not on
     * g_cg_native_gate_stack by this point, so this store can never race a
     * still-open in-progress read for the SAME decl — there is no such read
     * to race, by construction. A decl not registered in the spawn graph
     * (gidx < 0 — not expected for anything reaching this function; see
     * task_is_async_eff's own registration argument) stores no verdict of
     * its own, which costs only that one decl's speedup, never correctness;
     * the promote/re-tag scan over the entries tagged with THIS frame's
     * epoch runs regardless, since those entries exist whether or not this
     * frame is itself indexed. */
    int low = g_cg_native_gate_lowlink;
    if (low >= my_index) {
        /* ROOT: this verdict is final, and so is every tentative verdict
         * that leaned on it — all of them when it lowers, only the FALSE
         * ones when it does not (monotonicity, doc above). */
        if (gidx >= 0) {
            g->native_verdict[gidx] = ok ? 2 : 1;
        }
        /* The scan only has work when some tentative entry is live. */
        tent_scan_check(g, my_epoch);
        for (size_t j = 0; g->native_tent_live != 0 && j < g->count; j++) {
            if (g->native_tent_epoch[j] == my_epoch) {
                if (ok || g->native_tent_ok[j] == 0) {
                    g->native_verdict[j] = g->native_tent_ok[j] ? 2 : 1;
                }
                g->native_tent_epoch[j] = 0;
                g->native_tent_live--;
            }
        }
    } else {
        /* NON-ROOT: tentative on frame `low`, and every entry that leaned
         * on THIS frame now leans on `low` too (RE-TAG) — when this frame
         * LOWERS. When it does NOT, a tentative TRUE that leaned on it was
         * computed under a provisional "this frame lowers" that is now
         * known false, and the root ending true would not repair it (the
         * review's finding: monotonicity says a false callee can only
         * lower a caller, not that it must), so such an entry is DROPPED
         * and re-derived later, while a tentative FALSE is final by the
         * same monotonicity. No reachable shape pins this today — every
         * task_is_native call site declines on a false callee, which is
         * exactly the unstated invariant this branch stops relying on. */
        /* `low` names an OPEN frame below this one: every value folded
         * into the lowlink is a stack index (an in-progress hit or a
         * tentative tag's index), never negative. */
        assert(low >= 0 && low < my_index);
        uint32_t low_epoch = g_cg_native_gate_epoch[low];
        /* Asked BEFORE this frame's own tag below, which is live from here
         * on but is tagged with `low_epoch`, never `my_epoch`: the scan is
         * for the entries that leaned on THIS frame. */
        bool leaned_on_me = g->native_tent_live != 0;
        tent_scan_check(g, my_epoch);
        if (gidx >= 0) {
            g->native_tent_epoch[gidx] = low_epoch;
            g->native_tent_index[gidx] = low;
            g->native_tent_ok[gidx] = ok ? 1 : 0;
            g->native_tent_live++;
        }
        for (size_t j = 0; leaned_on_me && j < g->count; j++) {
            if (g->native_tent_epoch[j] != my_epoch) {
                continue;
            }
            if (ok) {
                g->native_tent_epoch[j] = low_epoch;
                g->native_tent_index[j] = low;
            } else {
                if (g->native_tent_ok[j] == 0) {
                    g->native_verdict[j] = 1;
                }
                g->native_tent_epoch[j] = 0;
                g->native_tent_live--;
            }
        }
    }
    /* Fold this frame's lowlink into the enclosing frame's, so a dependence
     * on a frame further down propagates to every frame between. */
    g_cg_native_gate_lowlink = low < saved_lowlink ? low : saved_lowlink;
    return ok;
}

/* A task lowers natively. There is no generic arm: front-end
 * monomorphization DROPS generic originals (drop_generics) and the grammar
 * admits no generic METHOD, so no node reaching codegen satisfies
 * task_is_generic. A survivor would be a front-end regression; the
 * defensive arm below declines it BY NAME. Only the pure-data generic
 * STRUCT side still legitimately reaches codegen uninstantiated
 * (struct_emits_nothing). */
bool
task_is_native(const cg_t *cg, const velo_ast_node_t *task)
{
    if (task_is_generic(task)) {
        /* DEAD-BY-CONSTRUCTION, kept as a defensive decline (with
         * a NAME — a silent whole-program over-decline is the one symptom
         * a future front-end regression would have, and --why-not-native
         * must answer for it): drop_generics removes generic ORIGINALS
         * before codegen and the grammar admits no generic method. */
        return CG_DECLINE(task, "a GENERIC ORIGINAL reached codegen "
                                "(impossible after monomorphization)");
    }
    /* A FALLIBLE generator (`-> yields T ! E`) lowers: the step machine
     * carries a third outcome (VELO_GEN_FAILED) and an error out-parameter,
     * and the pull site routes it to the consumer's propagate path, so this
     * classifier agrees with the VM's for_iter_gen_fn. */
    return task_inst_is_native(cg, task->mod_id, task);
}

/* Does a heterogeneous tuple inside field type @p t turn uniform under the
 * active bind (`Tuple[T, str]` at T = str)? The field keeps the by-value
 * shape its declaration names, the value built for it is a uniform tuple, a
 * List: no C assignment joins them. */
static bool
tuple_turns_uniform(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    if (t->kind == VELO_LT_TUPLE && t->elem == NULL && t->elems != NULL) {
        bool same = t->nelems > 0;
        for (uint32_t i = 0; i < t->nelems; i++) {
            const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
            if (tuple_turns_uniform(cg, pos)) {
                return true;
            }
            same = same && velo_lang_type_eq(tsubst_deep(pos),
                                             tsubst_deep(t->elems[0]));
        }
        return same;
    }
    if (t->kind == VELO_LT_STRUCT && t->sdecl != NULL &&
        struct_is_multi(cg, t->sdecl)) {
        /* the suffix names the instantiation, so the two spellings differ */
        return tuple_turns_uniform(cg, t->elem) ||
               tuple_turns_uniform(cg, t->key);
    }
    return (t->kind == VELO_LT_LIST || t->kind == VELO_LT_DICT ||
            t->kind == VELO_LT_SET || t->kind == VELO_LT_TUPLE) &&
           tuple_turns_uniform(cg, t->elem);
}

/* Every field of struct @p sdecl is a native type (scalar or another struct —
 * the whole-program gate then checks that struct too) with no default value,
 * resolved under instantiation @p inst (NULL for a non-generic struct). */
static bool
struct_fields_native(const cg_t *cg, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst)
{
    /* Bind the struct's type parameters (T -> int), as
     * emit_native_struct_def_one does when it emits the fields: a COMPOUND
     * field type (`xs: List[T]`) resolves its element through the active
     * substitution — field_ctype -> ctype_of_type(VELO_LT_LIST) reads
     * tsubst_resolve(elem) — so without the binding a `List[T]` field reads as
     * non-native (element an unresolved var) and the whole struct wrongly
     * boxes, though the def emitter would lower it. A bare-parameter field (`x:
     * T`) resolves via `inst` directly and needs no binding; this covers the
     * container / nested cases. */
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    bool ok = true;
    const char *fn_why = NULL;
    for (size_t i = 0; i < sdecl->items.count && ok; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cg_ctype_t fct = field_ctype(cg, sdecl, inst, f);
        fn_why = fct == CT_FUNC
                     ? fn_type_decline(
                           cg, field_type(sdecl, inst, f),
                           "a field's function type does not lower natively "
                           "(a None / fallible / non-native position)")
                     : NULL;
        /* A tuple FIELD is admitted like any native field type: the typedef
         * collection walks FIELD annotations too, and the per-shape typedefs
         * are emitted BEFORE the struct defs (a struct position emits
         * as a POINTER to a tag the struct defs below complete, which is
         * legal at file scope, so nothing dangles) — the field-aware collection
         * admits it. */
        if (!ct_is_native(fct)) {
            /* Reported against the FIELD, not the struct: the struct's name is
             * already on the enclosing program_is_native line, so naming the
             * field ADDS the one thing that line lacks. Otherwise a 12-field
             * struct means a manual field-by-field audit. */
            ok = CG_DECLINE(f, "a non-native field type");
        } else if (nsub > 0 &&
                   tuple_turns_uniform(cg, field_type(sdecl, inst, f))) {
            ok = CG_DECLINE(f, "a tuple field's positions agree under this "
                               "instantiation, so its value is a uniform "
                               "tuple");
        } else if (fn_why != NULL) {
            /* Per SIGNATURE: an unused `f: (int) -> None`
             * field still spells its C type in the struct definition. */
            ok = CG_DECLINE(f, fn_why);
        }
    }
    tsubst_restore(save);
    return ok;
}

/* A struct lowers to native C iff every field is a native type (a field DEFAULT
 * is fine — it is emitted natively at each construction that omits the field,
 * gated there; see the struct-ctor arm of native_expr_ok).
 * A GENERIC struct (Box[T]) is MONOMORPHIZED: a single instantiation lowers to
 * one struct; multiple distinct instantiations lower to one mangled struct
 * each, and each must have native fields under its own arguments. An
 * UNINSTANTIATED generic struct emits nothing and is vacuously native (dead,
 * like an unused generic task). A generic struct that declares METHODS never
 * reaches this gate as a generic at all: the front end monomorphizes it
 * (struct_is_monomorphized) into concrete per-instantiation
 * clones and drops the original — and velo_lang_codegen_c runs the recording
 * check itself, so that has always happened by the time this runs. A decl
 * with methods here is therefore concrete (pinned by the
 * native_generic_struct_methods_multi parity case). */
bool
struct_is_native(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    /* An uninstantiated generic emits NO monomorphization — so it lowers no
     * code and cannot block the program (every emit site skips it too). Checked
     * FIRST, so a method whose signature carries an unresolved `T` is never
     * type-gated (it would be, and box, without a substitution to resolve). */
    if (struct_emits_nothing(cg, sdecl)) {
        return true;
    }
    bool generic = struct_decl_is_generic(sdecl);
    bool multi = generic && struct_is_multi(cg, sdecl);
    /* Methods are native free functions (velo_user_<Struct>___S___<m>(self,
     * …)): the struct stays native as long as each method's body/signature is
     * native. `multi` cannot hold here: the front end monomorphized every
     * generic struct WITH methods into concrete clones (see the header
     * comment), so these are a concrete decl's methods, checked under no
     * substitution. */
    if (sdecl->b != NULL && sdecl->b->items.count > 0) {
        assert(!multi); /* monomorphized away — see the header comment */
        for (size_t i = 0; i < sdecl->b->items.count; i++) {
            const velo_ast_node_t *m = sdecl->b->items.items[i];
            /* An async method lowers like an async task: the drivers
             * route a task_needs_async_lowering method through
             * emit_native_async_struct / emit_native_async_run (never the
             * sync emitter, whose walking into a park was a compiler
             * SEGFAULT — the containment this line replaces fenced exactly
             * that, three defects deep). So the method gate IS the task
             * gate: task_is_native's async branch validates an async body
             * against the async emitters, and its sync branch still refuses
             * what neither emitter lowers. The old extra terms (any park, any
             * async call) would now refuse programs both emitters handle —
             * over-declining, the class examples_lower_natively exists to
             * catch. */
            if (!task_is_native(cg, m)) {
                return false;
            }
        }
    }
    if (multi) {
        const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
        int count = collect_struct_insts(cg, sdecl, insts);
        if (count < 1) {
            return false;
        }
        for (int k = 0; k < count; k++) {
            if (!struct_fields_native(cg, sdecl, insts[k])) {
                return false;
            }
        }
        return true;
    }
    /* An uninstantiated generic returned true up front (struct_emits_nothing),
     * so here `generic` implies a single concrete instantiation. */
    return struct_fields_native(cg, sdecl, struct_single_inst(cg, sdecl));
}

/* An enum lowers to native C iff every method's body/signature does — the
 * enum-side twin of struct_is_native's method loop, minus every concern that
 * loop carries for a reason an enum categorically does not have: no fields (an
 * enum's `items` are int-valued members, not a native/non-native field list),
 * and no generic/monomorphization story (an enum's `c` is always NULL, so there
 * is no multi-instantiation branch to mirror). Without this, an enum method
 * that itself declines would be accepted as "native" and crash the emitter
 * downstream instead of cleanly declining here, like a struct's would. */
bool
enum_is_native(const cg_t *cg, const velo_ast_node_t *edecl)
{
    if (edecl->b == NULL) {
        return true; /* no methods: nothing to gate */
    }
    for (size_t i = 0; i < edecl->b->items.count; i++) {
        if (!task_is_native(cg, edecl->b->items.items[i])) {
            return false;
        }
    }
    return true;
}
