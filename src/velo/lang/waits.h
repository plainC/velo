/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file waits.h
 * @brief "Can this call SUSPEND its caller?" — the call half of the checker's
 *        "a defer body cannot wait" rule (`typecheck_defer.c`), shared
 * with the cancel plan (S1, `cancel_plan.c`, whose walk the exit plan reuses,
 *        `plan_walk.h`). PRIVATE to the lang library.
 *
 * ONE copy of the classification: what a WAIT is (the parking builtins, a
 * bounded `send`, the TLS parking `@native`s, a complex / coroutine
 * `@extern`) and how a CALL reaches one transitively (a task, a method, a
 * protocol method on every satisfying struct, a constructor's field
 * defaults, a function value's every possible target), is the S0 walker's
 * — the defer rule asks it "does this defer body wait?", the cancel plan
 * asks it "is this call a resume point?". typecheck_defer.c's file doc is
 * the full list; this header only exposes the query.
 *
 * Only meaningful after the RECORDING check (it reads @c resolved_decl,
 * @c rtype and the operator-dunder rewrites).
 */
#ifndef VELO_LANG_WAITS_H
#define VELO_LANG_WAITS_H

#include "velo/lang/ast.h"

/** A query context over one checked PROGRAM: the program-wide bounded-send
 * latch, the function-value target set and a memo of callees already proved
 * wait-free, each built once and reused by every query. */
typedef struct velo_lang_waits velo_lang_waits_t;

/** WHICH notion of "wait" a query answers. The three differ only at the
 * leaves — what a builtin call or a loop does — never in how a call reaches
 * a callee. */
typedef enum velo_lang_wait_mode {
    /** The checker's rule (DEC-DC-1 (a)): everything that can suspend the
     * task on another task, on time, on a socket or on TLS. FILE I/O is NOT
     * one (the carve-out). MUST stay 0: the checker's rule zero-initialises
     * its context. */
    VELO_LANG_WAIT_MODE_CHECK = 0,
    /** Where the NATIVE backend suspends: CHECK minus a DIRECT `accept_tls` /
     * `connect_tls` (park POSITIONS that never wait,
     * velo_nat_park_is_tls_wait), plus, in a program with the pipe latch
     * (`pipe()`), every `print`, File read / write and `for` over a File
     * (without it they wait in place on both backends). One TLS position or
     * one `reply` reached INSIDE a callee body still counts
     * (dw_native_position_in_callee): the position makes that callee a
     * state-machine task natively, so a sync call into it is an implicit
     * spawn + await — the answer is then @ref VELO_LANG_WAIT_CALLEE. */
    VELO_LANG_WAIT_MODE_NATIVE,
    /** Where the VM parks: NATIVE's rules, minus EVERY `accept_tls` /
     * `connect_tls`, direct or in a callee (the VM runs a callee as frames,
     * and neither op suspends one), plus a comprehension over a File under
     * the pipe latch. So neither backend mode's answer set contains the
     * other's: a call into a callee that reaches only a TLS park position or
     * a `reply` is a NATIVE-only park, a comprehension over a File a VM-only
     * one. */
    VELO_LANG_WAIT_MODE_VM,
    VELO_LANG_WAIT_MODE_COUNT
} velo_lang_wait_mode_t;

/** What @ref velo_lang_waits_call found. */
typedef enum velo_lang_wait_reach {
    /** The call cannot suspend its caller. */
    VELO_LANG_WAIT_NONE,
    /** The CALL ITSELF parks: a parking builtin (`recv`, `accept`, `connect`,
     * the socket reads/writes, a `send` under the bounded latch, or — in the
     * backend modes, under the pipe latch — `print`, `read`/`readline`/
     * `lines`/`write`), a TLS parking `@native`, a complex or coroutine
     * `@extern`; per mode, see @ref velo_lang_wait_mode_t. */
    VELO_LANG_WAIT_DIRECT,
    /** A user CALLEE (task, method, protocol method, constructor, function
     * value) can reach a wait — the caller parks while the callee runs. Also
     * the conservative answer for a chain past the walker's depth cap and
     * for an allocation failure. */
    VELO_LANG_WAIT_CALLEE
} velo_lang_wait_reach_t;

/** A query context over the checked @p program (NULL on OOM or a NULL
 * program). Release with @ref velo_lang_waits_destroy. */
velo_lang_waits_t *velo_lang_waits_create(const velo_ast_node_t *program);

/** A context that counts no FILE PARK SITE (velo/lang/file_park_plan.h):
 *  the one the site table itself is built with. */
velo_lang_waits_t *
velo_lang_waits_create_without_sites(const velo_ast_node_t *program);

/** Can the body of the task @p decl suspend, in the sense of @p mode? True
 *  when unsure (out of memory). */
bool velo_lang_waits_body(velo_lang_waits_t *w, const velo_ast_node_t *decl,
                          velo_lang_wait_mode_t mode);

/** Release @p w. NULL-safe. */
void velo_lang_waits_destroy(velo_lang_waits_t *w);

/**
 * @brief Can the CALL @p call suspend its caller, in the sense of @p mode?
 *
 * Any node that is not a CALL answers @ref VELO_LANG_WAIT_NONE.
 */
velo_lang_wait_reach_t velo_lang_waits_call(velo_lang_waits_t *w,
                                            const velo_ast_node_t *call,
                                            velo_lang_wait_mode_t mode);

/**
 * @brief Is the CALL @p call a HIDDEN SPAWN natively: does its callee (any
 * implementation of a protocol slot, any target of a function value) reach a
 * native park, so the C backend spawns it as a child and awaits it? Then
 * every argument it copies, and its result, is a value minted at the call.
 *
 * A @ref VELO_LANG_WAIT_MODE_NATIVE @ref VELO_LANG_WAIT_CALLEE answer, the one
 * the cancel plan's CALL park with its call-join reads (cancel_plan.c's
 * cp_call). Not velo_lang_task_may_park: a callee that only replies or only
 * reaches a TLS park position parks nowhere, yet is a hidden spawn. True when
 * unsure (a NULL @p w, out of memory).
 *
 * READERS (keep exact): escape.c's user_call (a hidden spawn's copied
 * parameters bind FRESH) and codegen_async_spawn.c's belt where a hidden
 * spawn hands a frame borrower the caller's region pool.
 */
bool velo_lang_call_hides_spawn(velo_lang_waits_t *w,
                                const velo_ast_node_t *call);

/** True when the program @p w walks is under the pipe latch
 *  (velo_lang_program_pipe_latched): a `for` over a File is then a native park
 *  too. */
bool velo_lang_waits_has_pipe(velo_lang_waits_t *w);

/** Is @p n a FILE PARK SITE of the program @p w walks
 *  (velo/lang/file_park_plan.h)? False for a context made
 *  @ref velo_lang_waits_create_without_sites. */
bool velo_lang_waits_file_site(velo_lang_waits_t *w, const velo_ast_node_t *n);

/** The pipe latch, under which a print, a write and a File read are parks:
 *  true when the declarations of @p program that the C backend would keep
 *  call `pipe()`, or read standard input and hold a `spawn` (a read that
 *  waited in place would stall the other tasks). Pruned, so the two backends
 *  read one answer. An unchecked tree, which has no reachable set, answers
 *  for all of it. */
bool velo_lang_program_pipe_latched(const velo_ast_node_t *program);

#endif /* VELO_LANG_WAITS_H */
