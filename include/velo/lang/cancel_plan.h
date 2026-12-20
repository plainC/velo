/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file cancel_plan.h
 * @brief The shared CANCEL PLAN (DEC-DC-6 (a); design in
 *        docs/defer-on-cancel-design.md §4-§5): for one task body, every
 *        point where a cancel can land and the ordered cleanup that must run
 *        there.
 *
 * A task is cancelled only while it is SUSPENDED — parked, or queued at a
 * coop yield (§6.11) — so the cleanup a cancel owes is a function of WHERE it
 * was suspended. Arming a `defer` is lexical and so is opening a Domain, so
 * that cleanup is known at compile time: this plan computes it ONCE, over the
 * CHECKED AST, for both backends and the `--dump-cancel-plan` trace — the
 * escape.c pattern (velo_lang_scope_value_escapes_carrying), and the seed of
 * the exit-edge layer (§8).
 *
 * THE MODEL (§4.1-§4.2). A plan has two tables:
 *
 * - OBLIGATIONS (@ref velo_lang_cancel_ob_t): one per `defer:` / `errdefer:`
 *   node, one per `with Domain()` scope (its CANCEL-JOIN), and one per call
 *   to a parking callee (the IMPLICIT SYNC-CALL NURSERY's cancel-join, §4.1's
 *   third kind). Each names the obligation that runs NEXT (@c prev, -1 = the
 *   chain end), so the obligations of a task form a TREE whose root-ward
 *   paths are the chains: a defer's @c prev is what was armed just before it,
 *   a scope join's @c prev is what was armed when the scope opened. One
 *   landing per obligation, never one per park (§4.2).
 * - PARK POINTS (@ref velo_lang_cancel_park_t): every AST position a cancel
 *   can be observed at, each with its chain HEAD and the EXPLICIT triple
 *   (@c defer_top, @c scope_depth, @c joining_scope) §4.3 requires — the
 *   head is computed here from the AST, never from a backend's live defer /
 *   Domain stacks (the review's B1).
 *
 * THE ORDER a chain encodes (§5): per scope, innermost first, that scope's
 * armed defers LIFO (errdefers included — DEC-DC-3 (b): an errdefer runs on
 * the error exit AND on cancellation) and THEN its cancel-join; then the next
 * scope out; then the task-level defers. A defer armed AFTER a park, or in a
 * block that already exited (an earlier loop iteration, a sibling branch),
 * is not on that park's chain. A park taken AFTER a scope's defers already
 * ran — its fall-through drain-join, or the join an escaping
 * `return`/`fail`/`!`/`break`/`continue` emits per scope it leaves — heads at
 * that scope's JOIN, whose @c prev is the obligations at the scope's ENTRY:
 * the block's defers are never run twice (§4.3).
 *
 * WHAT IS A PARK POINT, per backend (@ref velo_lang_cancel_park_t::backends):
 * - BOTH: `sleep`, `await`, `select`, a coop loop's yield, `for v in ch`,
 *   the parking builtins (`recv`, `accept`, `connect`, `sock_recv`,
 * `sock_read[_bytes]`, a TIMED `sock_write[_bytes]`, a `send` under the
 * bounded-channel latch), a TLS `@native` that waits (handshake / read /
 * write), a complex / coroutine `@extern`, a Domain's fall-through drain-join
 * and its escape-edge joins, and a call to a user callee that can wait
 * (natively an implicit spawn + await; on the VM the caller frame's resume
 * point is the CALL) — the classification is the S0 walker's
 * (src/velo/lang/waits.h), never a second copy.
 * - NATIVE ONLY: a call to a user callee that reaches an
 *   `accept_tls` / `connect_tls` but no wait. Natively that park POSITION
 *   makes the callee a state-machine task, so the caller spawns and awaits
 *   it (a CALL park with its CALL_JOIN); on the VM the callee's frames never
 *   suspend.
 * - VM ONLY: FILE I/O (`read`/`readline`/`lines`/`write`/`print(file=)`, a
 *   `for` or comprehension over a File) and a call whose callee reaches only
 *   file I/O. The VM parks there on IO_WAIT; natively they are plain blocking
 *   calls with no resume state, unless the program is under the pipe latch
 *   (a `pipe()`, or a stdin read beside a `spawn`).
 * - NOT a park: `spawn` (it mints a future), `d.cancel()`, a call to a
 *   generator (a generator never parks — a parking pull faults), a Domain
 *   deadline's own sub-park (it reuses the parked statement's state),
 *   `accept_tls` / `connect_tls` called DIRECTLY (each takes a native resume
 *   LABEL but never stores `user_state` — they never wait). The checker's
 *   defer rule still counts both as waits (waits.h's MODE_CHECK).
 * - NOT in the plan, by construction: the native terminate-phase unwind join
 *   and an implicit owner's END drain. Both run after every armed defer of
 *   the body already ran (the end drain follows the body's fall-through /
 *   `return` defers), so their head is the chain end; the state allocator
 *   that reserves them (codegen_async_domain.c) names them itself.
 *
 * READERS (keep this list exact — CLAUDE.md's named-predicate rule):
 *   - cancel_plan.c  velo_lang_cancel_plan_trace (`--dump-cancel-plan`) — S1
 *   - tests/unit/test_lang_cancel_plan.c (the shape table, and the
 *     cross-check of every row's park census against BOTH backends) — S1
 *   - codegen_async_domain.c  the native non-owner chain: cg_cancel_note
 *     at every resume-label site looks its head up here
 *     (velo_lang_cancel_plan_find +
 *     _run_head), task_has_cancel_chain asks _has_chain, and
 *     emit_cancel_chain emits one landing per obligation on a chain — S2
 *   - compiler.c  the VM chain: emit_park keys every park opcode's resume pc
 *     here (several sites may share one key — see
 *     velo_lang_cancel_park_t::node; CALLs are keyed since S4), and
 *     compile_cancel_landings compiles the landings after HALT — S2
 *   - codegen_async_domain.c / compiler.c  the per-scope cancel-join landings
 *     (SCOPE_JOIN obligations: a reserved resume state natively, a
 *     CANCEL_JOIN opcode on the VM) and the escape/fall-through join heads,
 *     each keyed on (escaping node / WITH, scope) — S3
 *   - exit_plan.c (through plan_walk.h)  the exit plan reads
 *     the obligation chain this walk builds, at every escape — the ONE
 *     walker both plans share
 *   - codegen_async_domain.c / compiler.c / vm.c  the implicit sync-call
 *     nursery's cancel-join (CALL_JOIN obligations: a reserved resume state
 *     natively, whose landing waits for the callee and adopts a fault its
 *     chain raised), the VM's CALL keys and multi-frame cursor (CANCEL_END
 *     per frame), and the callee-frame chains
 */
#ifndef VELO_LANG_CANCEL_PLAN_H
#define VELO_LANG_CANCEL_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/types.h"

/** What an obligation does when a chain reaches it. */
typedef enum velo_lang_cancel_ob_kind {
    /** Run a `defer:` body (@c node is the DEFER). */
    VELO_LANG_CANCEL_OB_DEFER,
    /** Run an `errdefer:` body — it runs on cancel too (DEC-DC-3 (b)). */
    VELO_LANG_CANCEL_OB_ERRDEFER,
    /** Cancel-join a `with Domain()` scope (@c node is the WITH): wait for
     * its already-signalled children to settle, resumably (§5 rule 2). */
    VELO_LANG_CANCEL_OB_SCOPE_JOIN,
    /** Cancel-join the callee a sync call started (@c node is the CALL):
     * natively the child the implicit spawn minted; on the VM the callee is
     * frames of the same task, whose own chains run first, so a VM reader
     * skips it (@ref velo_lang_cancel_park_t::call_join). */
    VELO_LANG_CANCEL_OB_CALL_JOIN,
    /** ABORT a `with d.transaction():` block (@c node is the TRANSACTION):
     * discard its writes and release the commit gate it may hold
     * (docs/shared-collections-transactions.md §4.3). Armed for the body
     * only; the body never parks, so only a FAULT inside it, or a `!` / `fail`
     * out of it, runs this. */
    VELO_LANG_CANCEL_OB_TXN_ABORT,
    VELO_LANG_CANCEL_OB_KIND_COUNT
} velo_lang_cancel_ob_kind_t;

/** One obligation — one LANDING (§4.2). */
typedef struct velo_lang_cancel_ob {
    velo_lang_cancel_ob_kind_t kind;
    /** The DEFER / WITH / CALL node it belongs to. */
    const velo_ast_node_t *node;
    /** The obligation that runs after this one (an index into the plan's
     * @c obs), or -1 = the chain end. Always a LOWER index: an obligation's
     * successor was armed before it. */
    int32_t prev;
    /** SCOPE_JOIN: the scope's 0-based depth (0 = the outermost Domain of the
     * body). DEFER / ERRDEFER: how many Domain scopes were open when it was
     * armed. CALL_JOIN: the nursery the callee is spawned into — the
     * innermost open scope's depth + 1, or 0 for the implicit nursery of a
     * call outside every Domain. */
    uint32_t scope;
    /** The DEFER node whose body holds this obligation (a transaction, a
     * `with`, a nested defer inside a defer body), or NULL. */
    const velo_ast_node_t *in_defer;
} velo_lang_cancel_ob_t;

/** What kind of suspension a park point is. */
typedef enum velo_lang_cancel_park_kind {
    VELO_LANG_CANCEL_PARK_SLEEP,  /**< `sleep` (the SLEEP node). */
    VELO_LANG_CANCEL_PARK_AWAIT,  /**< `await` (the AWAIT node). */
    VELO_LANG_CANCEL_PARK_SELECT, /**< `select` (the SELECT node). */
    /** A coop loop's per-pass yield, keyed on the loop's BODY block (a
     * `coop for` over a channel / File also has its loop-head park on the
     * FOR node itself). Taken after the pass's own defers ran, so it heads
     * at the loop's ENTRY. */
    VELO_LANG_CANCEL_PARK_COOP_YIELD,
    /** `for v in ch` — the per-iteration channel park (the FOR node), at the
     * loop head, before the body's defers are armed. */
    VELO_LANG_CANCEL_PARK_CHAN_FOR,
    /** A parking builtin / TLS `@native` / complex or coroutine `@extern`
     * call (the CALL node; waits.h's DIRECT). */
    VELO_LANG_CANCEL_PARK_PARKING_CALL,
    /** A call to a user callee that can wait (the CALL node; waits.h's
     * CALLEE). Natively it carries a @c call_join. */
    VELO_LANG_CANCEL_PARK_CALL,
    /** Under the pipe latch: a `for` over a File (the FOR node, both
     * backends) or a comprehension over one (the COMPREHENSION node, VM
     * only). A File read / write call is a PARKING_CALL. */
    VELO_LANG_CANCEL_PARK_FILE_IO,
    /** A Domain's FALL-THROUGH drain-join (the WITH node; @c joining_scope
     * is its depth). */
    VELO_LANG_CANCEL_PARK_SCOPE_JOIN,
    /** The join an ESCAPING `return`/`fail`/`!`/`break`/`continue` emits for
     * one scope it leaves (the escaping node; one park per scope left,
     * told apart by @c joining_scope). */
    VELO_LANG_CANCEL_PARK_ESCAPE_JOIN,
    VELO_LANG_CANCEL_PARK_KIND_COUNT
} velo_lang_cancel_park_kind_t;

/** @ref velo_lang_cancel_park_t::backends bits. */
#define VELO_LANG_CANCEL_ON_NATIVE 1u
#define VELO_LANG_CANCEL_ON_VM 2u

/** One park point: where a cancel can land, and what it owes there. */
typedef struct velo_lang_cancel_park {
    velo_lang_cancel_park_kind_t kind;
    /** The parking node (see each kind). Keyed with @c joining_scope:
     * (node, joining_scope) is unique within a plan. ONE key may stand for
     * several VM EMISSION sites, every one of which looks up this park: the
     * file I/O of a defer body (inlined once per exit edge), and a `!`'s
     * escape join (compiler.c's TRYPROP arm emits the propagate edge, with
     * its DOMAIN_JOINs, once per error variant). Natively each is one
     * site. */
    const velo_ast_node_t *node;
    /** THE EXPLICIT TRIPLE (§4.3). @c defer_top: how many defer / errdefer
     * obligations are on the chain (the backends' armed-defer stack height a
     * head is taken at). @c scope_depth: how many Domain scopes' joins are
     * on it. @c joining_scope: for a SCOPE_JOIN / ESCAPE_JOIN park, the
     * depth of the scope being joined (its join heads the chain, and
     * @c defer_top is that scope's ENTRY floor); -1 otherwise. */
    uint32_t defer_top;
    uint32_t scope_depth;
    int32_t joining_scope;
    /** The LEXICAL chain head — an index into @c obs, or -1 = the chain
     * end (nothing to run). */
    int32_t head;
    /** A CALL park's CALL_JOIN obligation (whose @c prev is @c head), or -1.
     * The NATIVE head is @c call_join when set; the VM head is always
     * @c head (the callee frames' chains run before this frame's). */
    int32_t call_join;
    /** VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM — which
     * backends park here (WHAT IS A PARK POINT, above). Each consumer reads
     * only its own bit: velo_lang_cancel_plan_find answers by key alone, so
     * a park listed for the other backend is none at that consumer's site
     * (cg_cancel_note / emit_park skip it). */
    unsigned backends;
    /** Non-NULL when the park sits inside that DEFER's body — only file I/O
     * can (S0). Its head is the defer's own @c prev: whichever copy of the
     * body is running (an exit edge's inlined copy, or a landing the VM
     * resumes in place), the defers armed before it remain. */
    const velo_ast_node_t *in_defer;
    /** Non-NULL when the park sits inside that LAMBDA's body — its own frame
     * with nothing armed, so @c head is -1, and VM-only (the C backend
     * declines a lambda that can park). */
    const velo_ast_node_t *in_lambda;
} velo_lang_cancel_park_t;

/** The cancel plan of one task / method body. */
typedef struct velo_lang_cancel_plan {
    /** The TASK_DECL (a task or a method). */
    const velo_ast_node_t *decl;
    /** True for a generator body: it never parks (gen_body_reject_parks; a
     * parking pull faults), so it has no park points, only the obligations a
     * FAULT in it runs, spawned or pulled — and an abandoned
     * instance runs no armed defers on cancel (DEC-568-1 (iii)
     * holds even though a consumer's `break` / `return` /
     * `!` close the instance -- its close rows are the gen plan's,
     * gen_plan.h, never this plan's). */
    bool is_generator;
    velo_lang_cancel_ob_t *obs;
    size_t n_obs;
    velo_lang_cancel_park_t *parks;
    size_t n_parks;
} velo_lang_cancel_plan_t;

/**
 * @brief Build the cancel plan of @p decl, a TASK_DECL with a body (a task or
 * a struct/enum method) of the checked @p program.
 *
 * Only meaningful after the RECORDING check (velo_lang_typecheck_types),
 * and only while the typeinfo that check produced is ALIVE: it reads
 * @c resolved_decl and @c rtype, and the C backend's own re-check re-stamps
 * every @c rtype and frees its typeinfo when it returns (codegen_emit) — so
 * build the plan inside the checked window that will read it (a backend:
 * after its own check; a caller of velo_lang_codegen_c: BEFORE it). The plan
 * itself holds only AST pointers, which outlive any typeinfo. Parks are
 * listed in source (evaluation) order; obligations in arming order.
 *
 * @return VELO_SUCCESS with @p *out set (release with
 * @ref velo_lang_cancel_plan_destroy); VELO_ERROR_INVALID_ARGUMENT for a NULL
 * argument or a body-less decl; VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_cancel_plan_create(const velo_ast_node_t *program,
                                               const velo_ast_node_t *decl,
                                               velo_lang_cancel_plan_t **out);

/** Release @p plan. NULL-safe. */
void velo_lang_cancel_plan_destroy(velo_lang_cancel_plan_t *plan);

/** The park at (@p node, @p joining_scope) in @p plan, or NULL. Pass -1 for
 * every park that is not a SCOPE_JOIN / ESCAPE_JOIN. */
const velo_lang_cancel_park_t *
velo_lang_cancel_plan_find(const velo_lang_cancel_plan_t *plan,
                           const velo_ast_node_t *node, int32_t joining_scope);

/**
 * @brief The obligation @p backend (VELO_LANG_CANCEL_ON_NATIVE or _ON_VM)
 * RUNS first when a cancel lands at @p park — the head of the chain it
 * executes — or -1: nothing.
 *
 * ONE copy so both backends agree (§9). Since S4 every park runs its whole
 * chain: defers and errdefers (S2, DEC-DC-3 (b)), Domain SCOPE joins (S3:
 * a SCOPE_JOIN / ESCAPE_JOIN park heads at its scope's own join, whose
 * successor is what was armed at the scope's ENTRY, so a block's
 * already-run defers never run twice — §4.3), and CALL parks (S4). The one
 * difference between the backends is a CALL park's head: NATIVELY the
 * callee of a sync call is a separate task the caller implicitly spawned,
 * so the caller's chain begins with that child's CALL_JOIN
 * (@ref velo_lang_cancel_park_t::call_join) — the callee runs its own chain
 * while the caller waits there; on the VM the callee is frames ABOVE the
 * caller's, whose chains the multi-frame driver runs first, so the
 * caller's head is the lexical @c head. A park in a LAMBDA frame (VM only)
 * has head -1 by construction — a lambda body is an expression, nothing is
 * armed in it — and the frames below it run their own chains.
 */
int32_t velo_lang_cancel_plan_run_head(const velo_lang_cancel_plan_t *plan,
                                       const velo_lang_cancel_park_t *park,
                                       unsigned backend);

/** The index of @p plan's DEFER / ERRDEFER obligation for the DEFER node
 * @p node, or of its SCOPE_JOIN for the WITH node @p node — a fault site's
 * head (fault_plan.h's @c armed) — or -1 when @p node is NULL or not one. */
int32_t velo_lang_cancel_plan_ob_of(const velo_lang_cancel_plan_t *plan,
                                    const velo_ast_node_t *node);

/** True when some park of @p plan with a @p backend bit
 * (VELO_LANG_CANCEL_ON_NATIVE / _ON_VM) runs a chain
 * (@ref velo_lang_cancel_plan_run_head). */
bool velo_lang_cancel_plan_has_chain(const velo_lang_cancel_plan_t *plan,
                                     unsigned backend);

/** True when @p decl (a TASK_DECL, a generator's too) holds a
 * `defer:` / `errdefer:` or a transaction block (its ABORT) anywhere outside
 * a lambda — the cheap test a backend runs before building a plan, so a body
 * with nothing to run on a cancel or a fault costs no plan and emits the same
 * code as a body with no defers. */
bool velo_lang_cancel_body_has_defer(const velo_ast_node_t *decl);

/** The stable kebab-case id of @p kind (`sleep`, `scope-join`, …); never
 * NULL. */
const char *velo_lang_cancel_park_kind_id(velo_lang_cancel_park_kind_t kind);

/** The stable id of @p kind (`defer`, `errdefer`, `join`, `call-join`);
 * never NULL. */
const char *velo_lang_cancel_ob_kind_id(velo_lang_cancel_ob_kind_t kind);

/**
 * @brief Print @p plan, @p owner (a method's struct / enum, or NULL) naming
 * the declaration: a header line, then one line per park —
 *
 *     cancel-plan: <decl>@<line>: <n> park(s)
 *     park: <decl>@<line>:<col> <kind>[ '<name>'] [<top>/<depth>/<joining>]
 *         [vm-only] [native-only] [in-defer@<line>] [in-lambda@<line>]:
 *         <chain>
 *
 * (each park on ONE line), where <chain> is the obligations from the head
 * on — `call-join '<name>'@<line>`, `defer@<line>`, `errdefer@<line>`,
 * `join <d>@<line>` — comma-separated, or `end`. A generator prints its
 * header as `cancel-plan: <decl>@<line>: generator, never parks`.
 */
void velo_lang_cancel_plan_print(const velo_lang_cancel_plan_t *plan,
                                 const velo_ast_node_t *owner, FILE *out);

/**
 * @brief `--dump-cancel-plan`: print the plan of every task and struct/enum
 * method with a body of module @p mod_id (0: the main module; generic
 * templates skipped, their checked clones printed), in declaration order.
 * @p program must have been through the recording check. Returns the number
 * of plans printed, or (size_t)-1 on an allocation failure.
 */
size_t velo_lang_cancel_plan_trace(const velo_ast_node_t *program,
                                   uint16_t mod_id, FILE *out);

#endif /* VELO_LANG_CANCEL_PLAN_H */
