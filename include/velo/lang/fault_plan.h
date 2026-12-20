/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file fault_plan.h
 * @brief The shared FAULT-SITE PLAN (design in
 * docs/convergence-root-cause-design.md §5): for one task body, every
 * statement, head and lambda, and the position a fault raised while it runs is
 * blamed on.
 *
 * THE RULE IT COMPUTES is THE POSITION RULE (the
 * normative text and its eight corollaries: docs/lang/README.md, "Runtime
 * faults"; restated in faultmsg.h's header): a fault names the START of
 * the innermost STATEMENT being executed in the innermost velo frame that is
 * running, in the file that statement is written in. Before this plan each
 * backend derived the position on its own as it walked — the VM in
 * compile_stmt's cursor (`cur_line` / `cur_col`, read by record_position),
 * native in lower_native_stmt's and the async walkers' `cur_fault_site`
 * cursor (read by every fault edge) — and the three position fixes
 * (the native head stamp, the VM's caller-frame fallback,
 * the fused recv loop's cursor) each patched one walker where the
 * two had drifted. The plan computes the answer ONCE per node, over the
 * same lexical walk the cancel and exit plans use (plan_walk.h: one
 * walker), and both backends READ it:
 *
 * - a STATEMENT row (corollary 1's statement, 3's fused shape, 4's dunder
 *   body, 5's await, 6's macro expansion): blames its own start when the
 *   node carries a position, else the statement it is written in (a
 *   synthesized statement — a desugar — reports what the source shows);
 *   none at all at the body's top;
 * - a HEAD row (corollary 1: an `if` / `elif` / `while` condition, a `for`
 *   iterable, a `match` scrutinee or arm guard, a `with` deadline /
 *   isolate, a `select` arm's future): blames its STATEMENT, never an arm
 *   or body statement, nor the caller — the F1 rows; a chained `elif` is a
 *   statement of its own, so its condition blames the `elif`; likewise a
 *   `select` `timeout <ms>:` arm, so its duration (owner still the
 *   `select`) blames the `timeout` arm (DEC-546-4 (a): the
 *   operand's own statement). A Domain deadline's row is the `with`'s, and
 *   native stamps it right after the deadline (lower_native_head_bail);
 * - a LAMBDA row (corollary 2): blames NOTHING of its own — a lambda body
 *   is a frame, and the statement that CALLS it is found at run time (the
 *   VM's done: caller-frame fallback, F2; native's calling statement's
 *   edge, since the lambda helper stamps no site of its own);
 * - a PRELUDE body (corollary 8, @c frameless): its rows blame as above,
 *   but a fault's position skips the frame, as a lambda's does, and is
 *   found at run time at the nearest caller frame outside the prelude.
 *
 * A macro expansion's nodes carry the invocation's position (meta.c stamps
 * them), so corollary 6 is the statement row of the stamped node; the
 * file (the module path) is the frame's, threaded by each backend as
 * before (`co->cur_mod`, the emitter's `mod`), never the node's — the
 * loader stamps `mod_id` on declarations only.
 *
 * READERS (keep this list exact — CLAUDE.md's named-predicate rule):
 *   - fault_plan.c  velo_lang_fault_plan_trace (`--dump-fault-plan`)
 *   - tests/unit/test_lang_fault_plan.c (the shape table, and the
 *     every-statement-has-a-row check over its fixture cases)
 *   - compiler.c  compile_one builds one per body (`fplan`, a lambda's
 *     sub-compiler inherits it); compile_stmt sets the position cursor
 *     from the statement's row, compile_head from a head's row around the
 *     head's own instructions, compile_lambda the lambda chunk's cursor
 *     from the lambda's row (none: no position table, F2's fallback);
 *     a statement with no row is a loud internal error
 *   - codegen_stmt_exit.c  cg_plan_site (one plan per emitted body, cached in
 *     cg_t beside the exit plans); codegen_stmt_lower.c
 *     cg_fault_site_index interns the row's blame (a node with no row is a
 *     loud internal error; a stack copy of the open escape is keyed on its
 *     original, as cg_plan_exit does) — every statement cursor write on
 *     both native walkers, the `elif` and fused-recv-loop (F3) cursor
 *     writes and the derived dunder's synthesized return go through it;
 *     codegen_stmt_exit.c lower_native_head_cond (the F1 head stamp),
 *     lower_native_head_leave (a `match` scrutinee's fault edge: no arm runs
 *     on a faulted subject; a stamp in a defer body) and
 *     lower_native_head_bail (a
 *     Domain deadline, a select timeout) intern the HEAD's row;
 *     codegen_struct_closure.c emit_closure_helpers lowers a lambda body
 *     under the lambda's row
 */
#ifndef VELO_LANG_FAULT_PLAN_H
#define VELO_LANG_FAULT_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/types.h"

/** What a site row keys. */
typedef enum velo_lang_fault_site_kind {
    VELO_LANG_FAULT_SITE_STMT,   /**< a statement */
    VELO_LANG_FAULT_SITE_HEAD,   /**< a statement's head expression */
    VELO_LANG_FAULT_SITE_LAMBDA, /**< a lambda (its own frame) */
    VELO_LANG_FAULT_SITE_KIND_COUNT
} velo_lang_fault_site_kind_t;

/** One site: the node a backend asks about, and the answer. */
typedef struct velo_lang_fault_site {
    /** The statement / head / lambda — the key. */
    const velo_ast_node_t *node;
    velo_lang_fault_site_kind_t kind;
    /** The statement @c node is written in (a HEAD's own statement); NULL
     * for a statement at the body's top. */
    const velo_ast_node_t *owner;
    /** The node whose START (line:col) a fault under @c node is blamed on,
     * or NULL: no position of its own (a lambda; a position-less statement
     * at the body's top). */
    const velo_ast_node_t *blame;
    /** What a fault under @c node RUNS first (docs/defer-on-cancel-design.md
     * §10): the DEFER / errdefer node or the Domain WITH (its cancel-join)
     * armed last in the frame there — the head of the cancel plan's chain,
     * by node, so a backend finds it in its own plan
     * (velo_lang_cancel_plan_ob_of) — or NULL when nothing is armed. Inside
     * a defer body it is what was armed before that defer. */
    const velo_ast_node_t *armed;
} velo_lang_fault_site_t;

/** The fault plan of one task / method body. */
typedef struct velo_lang_fault_plan {
    /** The TASK_DECL (a task, a method, a generator). */
    const velo_ast_node_t *decl;
    /** A prelude body (corollary 8): its rows keep their real blames,
     * which the debugger reads (bt, breakpoints, stepping), but a FAULT
     * position skips the frame, so a fault in it (or in a prelude body it
     * calls) names the nearest non-prelude caller's statement, found at run
     * time: the VM's done: skips a frameless chunk as it skips a row-less
     * one; natively the body stamps site 0 (cg_fault_site_index), so the
     * caller's own first-write-wins stamp stands. */
    bool frameless;
    /** Every site, in walk (source) order. */
    velo_lang_fault_site_t *sites;
    size_t n_sites;
    /** PRIVATE: the find index — an open-addressed table of row indices
     * keyed on the node pointer (@c index_cap a power of two, load under
     * a half), so a backend's per-statement lookup is O(1) and a body's
     * compile stays linear in its size. Read through
     * velo_lang_fault_plan_find only. */
    uint32_t *index;
    size_t index_cap;
} velo_lang_fault_plan_t;

/**
 * @brief Build the fault plan of @p decl, a TASK_DECL with a body. Purely
 * lexical: it reads no type information, so it needs no checker. The plan holds
 * only AST pointers.
 *
 * @p program (the merged PROGRAM, or NULL for one the loader never made)
 * says which module @p decl is in, so a PRELUDE body's plan is marked
 * @c frameless.
 *
 * @return VELO_SUCCESS with @p *out set (release with
 * @ref velo_lang_fault_plan_destroy); VELO_ERROR_INVALID_ARGUMENT for a
 * NULL @p decl / @p out or a body-less decl; VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_fault_plan_create(const velo_ast_node_t *program,
                                              const velo_ast_node_t *decl,
                                              velo_lang_fault_plan_t **out);

/** Release @p plan. NULL-safe. */
void velo_lang_fault_plan_destroy(velo_lang_fault_plan_t *plan);

/** The site keyed on @p node in @p plan, or NULL. */
const velo_lang_fault_site_t *
velo_lang_fault_plan_find(const velo_lang_fault_plan_t *plan,
                          const velo_ast_node_t *node);

/** The stable id of @p kind (`stmt`, `head`, `lambda`); never NULL. */
const char *velo_lang_fault_site_kind_id(velo_lang_fault_site_kind_t kind);

/**
 * @brief Print @p plan, @p owner (a method's struct / enum, or NULL) naming
 * the declaration: a header line, then one line per site —
 *
 *     fault-plan: <decl>@<line>: <n> site(s)
 *     site: <decl>@<line>:<col> <kind>[ of <line>:<col>]: <line>:<col>|none
 *
 * where `of` names a head's statement and the answer is the blamed node's
 * start, or `none`.
 */
void velo_lang_fault_plan_print(const velo_lang_fault_plan_t *plan,
                                const velo_ast_node_t *owner, FILE *out);

/**
 * @brief `--dump-fault-plan`: print the plan of every MAIN-module task and
 * struct/enum method with a body (generators included; generic templates
 * skipped), in declaration order. Returns the number of plans printed, or
 * (size_t)-1 on an allocation failure.
 */
size_t velo_lang_fault_plan_trace(const velo_ast_node_t *program, FILE *out);

/**
 * THE MAY-FAULT RULE: can a built-in fault (out of memory included) be
 * raised while a statement or expression is evaluated? Conservative: true
 * unless the shape is one of the few below, each of which reads or writes a
 * word and allocates nothing. The rule is the shared part; each reader
 * classifies a node's recorded type its own way (@ref
 * velo_lang_fault_tclass_fn), so a backend's generic substitution is
 * honoured. It holds on the VM too: a frame's whole operand depth is
 * reserved when the frame is entered (vm.c vm_frame_need), so no instruction
 * of these shapes grows the operand stack.
 *
 * READERS (keep this list exact):
 *   - typecheck_flow.c  fault_check_decl: a statement that cannot fault (and
 *     whose exit edge runs no code, velo_lang_exit_plan_runs_code) is no
 *     fault exit of the moved-handle check (DEC-99-3)
 *   - codegen_stmt_exit.c  lower_native_head_cond / _head_site / _head_leave
 *     / _head_bail: a head that cannot fault gets no site stamp and no edge
 *   - codegen_stmt_lower.c  lower_native_stmt: a leaf statement that cannot
 *     fault gets no fault jump after it
 *   - codegen_stmt_exit.c  lower_iter_step_check: a `for` whose STEP can
 *     fault (velo_lang_fault_for_step_may_fault) stamps its head's site
 */
typedef enum velo_lang_fault_tclass {
    VELO_LANG_FAULT_TCLASS_OTHER,  /**< anything else, or unknown */
    VELO_LANG_FAULT_TCLASS_SCALAR, /**< int, char, float, bool */
    VELO_LANG_FAULT_TCLASS_HANDLE, /**< File, Socket: a pointer copy */
    VELO_LANG_FAULT_TCLASS_KEYED,  /**< Dict, Set: a `for` step can fault */
} velo_lang_fault_tclass_t;

/** A reader's classification of @p n's recorded type. */
typedef velo_lang_fault_tclass_t (*velo_lang_fault_tclass_fn)(
    const velo_ast_node_t *n);

/**
 * @brief True when evaluating expression @p e provably cannot fault: a name
 * or a scalar literal, `not` of one, or a comparison / logical / wrapping
 * arithmetic (`+ - *`) combination of scalar operands that cannot fault.
 */
bool velo_lang_fault_expr_cannot_fault(const velo_ast_node_t *e,
                                       velo_lang_fault_tclass_fn tclass);

/**
 * @brief May evaluating statement @p stmt ITSELF fault? A compound statement
 * answers for its head only (each nested statement is asked on its own), and
 * an exit for its value only (the code its edge runs is the exit plan's,
 * velo_lang_exit_plan_runs_code). False for `pass`, `break`, `continue`;
 * an `if` / `elif` / `while` whose condition cannot fault; a `return` of
 * nothing or of a scalar that cannot fault; a binding or plain `=` / `+=` /
 * `-=` / `*=` of a scalar that cannot fault to a scalar name; a `=` of a
 * handle name to a handle name. True for everything else.
 */
bool velo_lang_fault_stmt_may_fault(const velo_ast_node_t *stmt,
                                    velo_lang_fault_tclass_fn tclass);

/**
 * @brief THE FOR-STEP RULE: may a STEP of `for` @p stmt fault, after its
 * iterable's one evaluation? True when the iterable is a Dict or Set
 * (VELO_LANG_FAULT_TCLASS_KEYED): a step faults when the collection gained or
 * lost an entry since the loop began, from the body or from a task it called
 * (faultmsg.h DICT_CHANGED_SIZE / SET_CHANGED_SIZE). Such a fault is a HEAD
 * fault: it blames the `for` (the iterable's head row), on both backends --
 * the VM's FOR_ITER sits under the `for`'s own cursor; native stamps the
 * head's site at the step check. False for anything else, a NULL or non-FOR
 * @p stmt included.
 */
bool velo_lang_fault_for_step_may_fault(const velo_ast_node_t *stmt,
                                        velo_lang_fault_tclass_fn tclass);

#endif /* VELO_LANG_FAULT_PLAN_H */
