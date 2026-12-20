/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape.h
 * @brief The scoped-pool ESCAPE PREDICATE (design in
 *        docs/scoped-pools-design.md §3) and the language-level facts it is
 *        built from.
 *
 * A scoped rewind frees everything a scope minted into its task's pools (VM)
 * or arena (native) when the scope exits. That is sound only when nothing the
 * scope minted is reachable afterwards and nobody else minted into the same
 * storage while the scope was open. @ref velo_lang_scope_value_escapes_carrying
 * is the ONE proof of that, written over the CHECKED AST (static type kinds and
 * the checker's call stamps — no codegen ctype, no VM state), so both backends
 * and the `--why-not-rewind` trace read the same verdict (DEC-SP-1 (a)).
 *
 * The posture is the region-slot gate's: a wrong decline costs a bounded
 * leak (today's behaviour); a wrong admission is a use-after-free on BOTH
 * backends at once. Every node kind the walk has no arm for escapes.
 *
 * Also here, because the predicate and codegen's region-slot gate share them:
 * - the kind-level COPY-CLASS table (@ref velo_lang_cross_class_of): which
 *   values a spawn argument / a channel element crossing COPIES on both
 *   backends and which it SHARES;
 * - the INTERPROCEDURAL DISCIPLINE (@ref velo_lang_escape_callee_visit): how
 *   a must-not-escape walk enters a callee's body — the visited path, the
 *   depth cap, cycle = escape, an `@extern` body = escape, an `@native` body
 *   trusted. codegen_gate_escape.c's callee_param_safe reaches it through
 *   a thin adapter, so the rule has one copy and two questions asked of it.
 *   The scope predicate admits one kind of CYCLE answer itself: a call back
 *   into a callee frame entered with classes that cover the call's
 * (escape_callee.c cycle_covered).
 */
#ifndef VELO_LANG_ESCAPE_H
#define VELO_LANG_ESCAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/crossing.h" /* velo_lang_cross_edge_t (the shared edges) */
#include "velo/types.h"         /* velo_error_code_t */

struct velo_lang_type;

/** Which boundary a scope is (design §2.2 / §2.3). */
typedef enum velo_lang_scope_kind {
    /** One iteration of a `for` / `while` loop (its body; for a `while`,
     * its condition too). */
    VELO_LANG_SCOPE_ITERATION,
    /** One generator INSTANCE: the whole `for` statement that drives it,
     * iterable included. */
    VELO_LANG_SCOPE_INSTANCE,
    /** One CALL of a task: its whole body, from entry to a `return` or the
     * end of the body (the scope node is the TASK_DECL itself). Its
     * parameters hold values from before the mark; its result, when it is a
     * `str` / `bytes`, is copied across the rewind (@ref
     * velo_lang_call_scope_carries_result). */
    VELO_LANG_SCOPE_CALL,
    /** One CALL whose CALLER rewinds it once it has copied the result (@ref
     * velo_lang_call_result_scope_escapes): the CALL scope with every
     * `return` value the caller's, and an error exit keeping what the call
     * minted. */
    VELO_LANG_SCOPE_CALL_RESULT
} velo_lang_scope_kind_t;

/**
 * @brief Why a scope is not eligible for a rewind — the FIRST escape found.
 *
 * Each value has a stable rule id (@ref velo_lang_escape_reason_id, the
 * `--why-not-rewind` and test vocabulary) and a sentence
 * (@ref velo_lang_escape_reason_text). Appending is free; renumbering is
 * not needed by any reader, which keys on the id string.
 */
typedef enum velo_lang_escape_reason {
    VELO_LANG_ESCAPE_NONE = 0,           /**< eligible: nothing escapes */
    VELO_LANG_ESCAPE_NOT_A_SCOPE,        /**< not a loop of this task, or an
                                            INSTANCE asked of a non-for */
    VELO_LANG_ESCAPE_PARALLEL_LOOP,      /**< a `parallel` loop (not a scope)
                                          */
    VELO_LANG_ESCAPE_YIELD_IN_SCOPE,     /**< B3: the scope suspends at a yield
                                            while its consumer mints */
    VELO_LANG_ESCAPE_LAZY_PULL,          /**< an ITERATION over a lazy generator
                                            pull (an INSTANCE scope instead) */
    VELO_LANG_ESCAPE_AWAIT_OUTER_FUTURE, /**< the scope awaits a future it
                                            did not mint this pass (the VM
                                            caches the first await's copy
                                            in the cell, which outlives
                                            the pass) */
    VELO_LANG_ESCAPE_RETURN,             /**< a scope value is returned */
    VELO_LANG_ESCAPE_FAIL,              /**< a scope value is `fail`ed/raised */
    VELO_LANG_ESCAPE_PROPAGATE,         /**< a `!` propagates an error value */
    VELO_LANG_ESCAPE_OUTER_BINDING,     /**< stored into a binding that outlives
                                           the scope (B1's name-write forms) */
    VELO_LANG_ESCAPE_OUTER_MUTATION,    /**< a store into / growth of a list or
                                           struct not private to the scope */
    VELO_LANG_ESCAPE_DICT_SET_STORE,    /**< B5: a dict/set store into one not
                                           private to the scope */
    VELO_LANG_ESCAPE_OUTER_RECEIVER,    /**< B12: an implicit dunder on a
                                           receiver not private to the scope (an
                                           explicit method is walked with
                                           `self` OUTER) */
    VELO_LANG_ESCAPE_DISPATCH,          /**< a dispatch whose targets cannot
                                           be judged: a sum receiver, a generic
                                           template or a missing method (a
                                           protocol's satisfiers are walked).
                                           Defensive: the checker excludes
                                           each of these today */
    VELO_LANG_ESCAPE_FUNC_VALUE_CALL,   /**< a call through a function value */
    VELO_LANG_ESCAPE_SHARED_ARG,        /**< a mutable value not private to the
                                           scope handed to an `@extern`, a
                                           builtin not on the whitelist, or as
                                           a `*args` / `**kwargs` element (a
                                           user callee is walked instead,
                                           DEC-SP-9 (b)) */
    VELO_LANG_ESCAPE_UNKNOWN_CALLEE,    /**< a call the walk cannot resolve */
    VELO_LANG_ESCAPE_CALLEE_CYCLE,      /**< a recursive call whose classes
                                           the frame it cycles into does not
                                           cover (or a call back into the
                                           scope's own task) */
    VELO_LANG_ESCAPE_CALLEE_DEPTH,      /**< deeper than
                                           VELO_LANG_ESCAPE_MAX_DEPTH */
    VELO_LANG_ESCAPE_EXTERN_ARG,        /**< a scope value handed to `@extern`
                                           C code */
    VELO_LANG_ESCAPE_RETAINING_BUILTIN, /**< a scope value handed to a builtin
                                           not known to only read it */
    VELO_LANG_ESCAPE_SPAWN_SHARES,      /**< a scope value crosses a spawn
                                           SHARED (str/range/bytes/handle) */
    VELO_LANG_ESCAPE_SEND_SHARES,       /**< a scope value crosses a channel
                                           SHARED */
    VELO_LANG_ESCAPE_MINTS_HANDLE,      /**< DEC-SP-5: the scope mints a
                                           channel or a closure */
    VELO_LANG_ESCAPE_CARRY_CAP,         /**< more bindings and fields would
                                           carry than
                                           VELO_LANG_SCOPE_MAX_CARRY */
    VELO_LANG_ESCAPE_UNKNOWN_NODE, /**< a construct the walk has no arm for */
    VELO_LANG_ESCAPE_BUDGET,       /**< the interprocedural walk budget ran
                                      out */
    VELO_LANG_ESCAPE_OOM,          /**< out of memory while proving */
    VELO_LANG_ESCAPE_REASON_COUNT  /**< not a reason: the table size */
} velo_lang_escape_reason_t;

/** The first escape @ref velo_lang_scope_value_escapes_carrying found. */
typedef struct velo_lang_escape_why {
    velo_lang_escape_reason_t reason; /**< NONE when eligible */
    const velo_ast_node_t *node;      /**< where (NULL when eligible) */
    const velo_ast_node_t *decl;      /**< the declaration @c node is in: the
                                         scope's task, or a callee the walk
                                         entered */
} velo_lang_escape_why_t;

/**
 * @brief The generator declaration FOR @p loop is LOWERED as a lazy pull, or
 * NULL: escape.c's lazy_pull_decl (the generator the iterable calls) narrowed
 * by the conditions under which the VM's for_iter_gen_fn (and the native
 * native_gen_lazy_callee) collect EAGERLY instead — a generic template
 * callee, or a call that does not bind to the callee's parameters or binds
 * through a `*args` / `**kwargs` parameter. A lazy level owes a GEN_FREE on
 * every edge that leaves it, so this is the rule the exit plan and the VM's
 * loop lowering must agree on (compiler.c checks them level by level).
 *
 * READERS (keep this list exact; with its iterable half below):
 *   - exit_plan.c  ep_loop_is_lazy: a lazy level's GEN_FREE and its
 *     instance-vs-iteration rewind (S1; read by the VM through the plan)
 *   - codegen_gate_stmt.c  native_gen_lazy_callee, through
 *     @ref velo_lang_iter_lazy_pull_lowered (the native
 *     classifier is this rule, not a third copy of it) — read by the native
 *     gate (codegen_gate_stmt.c, codegen_gate_park.c), the sync FOR arm and
 *     lower_native_for (codegen_stmt_lower.c, codegen_stmt.c) and the async
 *     generator walker (codegen_async_gen.c)
 */
const velo_ast_node_t *
velo_lang_for_lazy_pull_lowered(const velo_ast_node_t *loop);

/**
 * @brief The ITERABLE half of @ref velo_lang_for_lazy_pull_lowered:
 * the generator declaration the for-in iterable @p it (a call, or a
 * fallible pull's TRYPROP around one) is lowered as a lazy pull of, or NULL —
 * the same rule without the loop's own `coop` / `parallel` test, for a
 * caller that holds only the iterable and asks the loop question itself (the
 * native gate declines a `coop for` over a lazy pull by name).
 * Readers: velo_lang_for_lazy_pull_lowered, and native_gen_lazy_callee (see
 * its readers above).
 */
const velo_ast_node_t *
velo_lang_iter_lazy_pull_lowered(const velo_ast_node_t *it);

/**
 * @brief May one call of @p task give back what it minted when it returns?
 * The CALL scope (@ref VELO_LANG_SCOPE_CALL) of
 * @ref velo_lang_scope_value_escapes_carrying: a non-generic, non-generator
 * task whose result is a machine word, a `str` or a `bytes` (and so never a
 * fallible union), none of whose `return` values is minted in the call unless
 * it is that `str` / `bytes` result, and whose body passes the predicate with
 * its parameters OUTER. A call left by a fault or an error keeps what it
 * minted (no backend rewinds there).
 * READERS (keep this list exact):
 *   - exit_plan.c  velo_lang_exit_plan_create: the plan's @c call_rewinds,
 *     which the VM compiler (compiler_exit.c emit_call_rewind) and the C
 *     backend (codegen_stmt.c lower_call_rewind) lower
 *   - escape_trace.c  velo_lang_scope_trace (`--why-not-rewind`'s `call`
 *     rows)
 *   - tests/unit/test_lang_escape.c
 * @p why, when non-NULL, receives the first escape found.
 */
bool velo_lang_call_scope_escapes(const velo_ast_node_t *program,
                                  const velo_ast_node_t *task,
                                  velo_lang_escape_why_t *why);

/**
 * @brief May a caller that copies the `str` result of a call of @p task out
 * (a long-lived store's copy) then give back everything the call minted?
 * The walk of @ref velo_lang_call_scope_escapes as a
 * @ref VELO_LANG_SCOPE_CALL_RESULT scope: any `return` value is the caller's
 * to copy, a fallible union's included, and an error exit (`fail`, `!`, a
 * raise) keeps what the call minted, since the caller rewinds only on the
 * edge that copied the result. Everything else the call mints must not
 * outlive it. True when it escapes.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_ll_value_scope (the plan's @c ll_value_scopes)
 */
bool velo_lang_call_result_scope_escapes(const velo_ast_node_t *program,
                                         const velo_ast_node_t *task);

/** Is @p task's result copied across its CALL scope's rewind: a `str` or a
 * `bytes`? Readers: escape.c chk_stmt (the `return` it admits),
 * exit_plan.c (the plan's call_carries, which the backends read) and
 * escape_trace.c. */
bool velo_lang_call_scope_carries_result(const velo_ast_node_t *task);

/** A substitution of a type the caller is specialising (codegen's
 * tsubst_resolve for a generic task's instantiation), or NULL. */
typedef const struct velo_lang_type *(*velo_lang_type_resolve_fn)(
    const struct velo_lang_type *t);

/**
 * @brief Does evaluating @p n provably put nothing in the task's pools /
 * arena (escape_mints.c)? A CLOSED allow-list: word literals and operators,
 * reads (a struct field of any type included), `len` / `range` and the word
 * builtins over words, word stores into an existing slot, word growth
 * stores (`xs.append(v)`, `s.add(v)`, `d[k] = v`) into a named container
 * whose elements and keys are words, loops over a range or a list, and a
 * `match` whose patterns test, compare or capture (its
 * subject, guards and arms judged the same way). Every other call and every
 * by-reference literal or operator answers false. A scope that mints
 * nothing is given no mark and no rewind; a wrong answer either way costs a
 * rewind or a leak, never a wrong free (not so for its comprehension-element
 * form, @ref velo_lang_comp_elem_mints_only_comps, which shares the list). @p
 * resolve maps a type the caller is specialising (NULL: none). READERS (keep
 * this list exact):
 *   - codegen_stmt.c  cg_loop_rewinds: a native loop pass that mints
 *     nothing gets no arena mark
 *   - escape_mints.c  velo_lang_call_scope_mints_nothing (its CALL form)
 */
bool velo_lang_scope_mints_nothing(const velo_ast_node_t *n,
                                   velo_lang_type_resolve_fn resolve);

/**
 * @brief Does evaluating comprehension element @p elem, a machine word,
 * provably put nothing in the task's arena but the containers of the list
 * and set comprehensions inside it? @ref velo_lang_scope_mints_nothing's
 * allow-list (no user call), where such a comprehension over a range or a
 * list / Array read, with one target, counts as nothing when its own parts
 * mint nothing, and less its growth stores: an `append` / `add` / dict store
 * into a container made before the pass grows it into storage minted after
 * the mark. Nothing left on the list allocates anything a value from before
 * the mark can reach (a struct's `__eq__` / `__hash__` cannot mutate, the
 * checker's read-only dunder rule), so once the word is computed every
 * allocation since the mark is unreachable: the pass may rewind before it
 * stores the word. Here a wrong yes is a use-after-free, so the list stays
 * closed.
 * READERS (keep this list exact):
 *   - codegen_stmt.c  lower_native_comprehension: an element whose
 *     comprehensions are built ahead (cg_comp_hoists) rewinds each pass
 */
bool velo_lang_comp_elem_mints_only_comps(const velo_ast_node_t *elem,
                                          velo_lang_type_resolve_fn resolve);

/**
 * @brief @ref velo_lang_scope_mints_nothing for the body of @p task as a
 * CALL scope, where a call of a user task counts as minting nothing when it
 * leaves nothing behind: its result is a word, every parameter gets a
 * written argument, and the callee is an eligible CALL scope or itself
 * mints nothing (a cycle counts as nothing). Such a call leaves nothing in
 * the caller's storage on either backend but the growth of a container it
 * was handed: that container was made before the caller's scope (whose
 * escape walk refuses the growth through a callee frame) or by it (which
 * mints). A callee that parks makes its caller park, and a parking task is
 * rewound by neither backend natively nor needs to be.
 * The task's own returned `str` may be its one mint (the caller keeps it,
 * so the call need not mark and carry it): a `return` of a str index or a
 * two-operand concatenation over reads, or of the name a top-level LET of
 * one binds when nothing else writes it.
 * READERS (keep this list exact):
 *   - exit_plan.c  velo_lang_exit_plan_create: such a task gets no mark
 *     (call_rewinds)
 *   - escape_trace.c  trace_call (`eligible (mints nothing)`)
 */
bool velo_lang_call_scope_mints_nothing(const velo_ast_node_t *program,
                                        const velo_ast_node_t *task);

/**
 * @brief Does each pass of @p loop, a loop of @p task, provably put nothing
 * in the task's arena or pools? @ref velo_lang_scope_mints_nothing with the
 * CALL form's rule for a call of a user task (one that leaves nothing counts
 * as nothing, a call back into @p task judged like any other), for a task
 * that parks nowhere but at a coop loop's per-pass yield on either backend
 * (velo_lang_task_may_park_beyond_coop; a parking task's native loop also
 * rewinds the futures a pass makes, which a callee's own rewind does not
 * give back). A loop holding a coop loop never qualifies. Such a loop
 * is given no ITERATION scope: nothing to mark, nothing to rewind.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_on_loop (the loop table's @c rewinds, which both
 *     backends read)
 *   - escape_trace.c  trace_loops (`eligible (mints nothing: no scope)`)
 */
bool velo_lang_loop_scope_mints_nothing(const velo_ast_node_t *program,
                                        const velo_ast_node_t *task,
                                        const velo_ast_node_t *loop);

/**
 * @brief Does the escape walk bind parameter @p j of @p decl as minted in the
 * pass (CLS_FRESH added) at a call that is a hidden spawn natively
 * (velo_lang_call_hides_spawn)? Yes for a parameter of a kind a hidden
 * spawn may copy, whose copy can hold a pointer-shared value (a str, bytes, a
 * tuple, a function value's captures), unless it is a `mut` struct or
 * container (passed by pointer). A copied argument's region joins the
 * caller's region pool only then.
 * READERS (keep this list exact):
 *   - escape.c  user_call (the binding itself)
 *   - codegen_async_spawn.c  the hidden spawn's belt: a copied argument
 *     whose region joins the caller's pool (arg_region_joins_frame) must be
 *     one this answers yes for, else the call fails
 */
bool velo_lang_hidden_spawn_binds_fresh(const velo_ast_node_t *decl, size_t j);

/**
 * @brief Can @p task park, on either backend: a park point of its cancel
 * plan outside a lambda (a call of a task that parks is one)? True when the
 * plan cannot be built. An installed region-root table of @p program
 * (velo_lang_region_roots_install) holds the answer once asked.
 * READERS (keep this list exact):
 *   - escape_region.c  method_slot_may_park (a slot's parking
 *     implementation)
 *   - escape_region.c  velo_lang_task_may_park_beyond_coop
 *   - escape_carry.c  method_confined, fresh_factory
 *   - exit_plan.c  ep_ll_value_scope
 */
bool velo_lang_task_may_park(const velo_ast_node_t *program,
                             const velo_ast_node_t *task);

/**
 * @brief velo_lang_task_may_park without a `coop` loop's own per-pass yield:
 * does @p task park anywhere else (an await, a receive, a join, a call of a
 * parking task)? A loop that mints nothing and holds no such park is no
 * ITERATION scope's customer even in a task that yields at an enclosing coop
 * loop, since a loop containing a coop loop is never "mints nothing"
 * (escape_mints.c).
 * READERS (keep this list exact):
 *   - escape_mints.c  velo_lang_loop_scope_mints_nothing
 */
bool velo_lang_task_may_park_beyond_coop(const velo_ast_node_t *program,
                                         const velo_ast_node_t *task);

/** How many CARRIED bindings and fields one scope may have: a scope with
 * one more that would carry is refused (VELO_LANG_ESCAPE_CARRY_CAP), never
 * rewound with it kept long-lived. At most cgcarry.h's
 * VELO_CGSTR_CARRY_MAX (one rewind's copy array). */
#define VELO_LANG_SCOPE_MAX_CARRY 8

/** How many intermediate struct fields a CARRIED PATH FIELD
 * (`name.p1. ... .pk.field`) may go through. */
#define VELO_LANG_CARRY_PATH_MAX 3

/**
 * @brief One CARRIED binding of an ITERATION or INSTANCE scope: a `str` /
 * `bytes` name the region writes and a later pass (or the code after the
 * loop) reads. Each backend copies its value out before the scope's rewind
 * and back in after it, at every rewind of the scope (the fall-through and
 * each break/continue edge; an INSTANCE scope rewinds once, where the
 * instance ends), so the one value read later survives and nothing else does.
 *
 * A CARRIED FUTURE (@c type a `Future[T]`, T a scalar, `str` or `bytes`;
 * ITERATION scopes only) is a name the pass writes before every read of it in
 * the region. Every rewind keeps the one cell it names then in the future
 * pool, with its settled result: the C backend's adopted region stays in the
 * region pool, the VM's await copy of a `str` / `bytes` result is copied out
 * and minted back into the cell. Kept past the mark, the cell is released by
 * the next rewind that finds the name holding another.
 */
typedef struct velo_lang_scope_carry {
    const char *name; /**< the binding's name (AST text, not owned) */
    uint32_t len;
    /** Its one static type (a `str`, a `bytes` or a carried future's
     * `Future[T]`): the VM's slot row and the C backend's variable
     * identity. */
    const struct velo_lang_type *type;
    /** A CARRIED FIELD (`name.field`, escape_carry.c): one ATTR store
     * target of the field, whose @c aux is its index; @c name is then the
     * struct binding and @c type the field's `str`. NULL for a binding. */
    const velo_ast_node_t *field;
    /** A CARRIED PATH FIELD's intermediate fields, root outward: ATTR
     * nodes whose @c aux, @c text and @c rtype name each field (`p1` of the
     * binding's struct, `p2` of p1's, ...); @c field is then a field of the
     * last one's struct. Each step may read None: a backend reads the field
     * only when every step is a struct. @c npath is 0 for a plain field. */
    const velo_ast_node_t *path[VELO_LANG_CARRY_PATH_MAX];
    uint32_t npath;
    /** A carried field's binding type (the struct @c name holds): the C
     * backend's variable identity and the VM's slot row. */
    const struct velo_lang_type *root_type;
} velo_lang_scope_carry_t;

/** The carried bindings of one scope (in name order of first write), then
 * its carried fields (in order of first store). */
typedef struct velo_lang_scope_carries {
    velo_lang_scope_carry_t at[VELO_LANG_SCOPE_MAX_CARRY];
    uint32_t count;
} velo_lang_scope_carries_t;

/**
 * @brief The scoped-pool escape predicate.
 *
 * True if (1) a by-reference value MINTED inside @p scope can be reached
 * after the scope exits — through a binding, a container, a child task, a
 * return / fail / `!`, a callee, or a mutation of a value that outlives the
 * scope — or (2) some OTHER party can mint into this task's pools/arena
 * while the scope is open (a yield inside the scope), or (3) the scope
 * consumes a future it did not mint this pass (the VM caches the first
 * await's result copy in the cell, above the scope's mark).
 * A finishing child never writes its parent's pools (its result waits in
 * a holder its future owns until the await), so a pending child is not
 * a reason by itself. Also
 * true when the scope mints a channel or a closure (DEC-SP-5; a File or
 * Socket lives in a handle pool no rewind touches) or contains a construct the
 * walk does not know. False ONLY when every by-ref value is proven to die with
 * the scope and the scope's storage is proven private to it.
 *
 * The return / fail / `!` reach counts in a CALL or INSTANCE scope only: an
 * ITERATION scope's mark is never rewound on a frame-ending edge
 * (velo_lang_exit_rewinds_loops).
 *
 * @p scope is a `for`/`while` node inside @p task's body. For
 * @ref VELO_LANG_SCOPE_ITERATION the scope is one pass of its body (and, for
 * a `while`, its condition); for @ref VELO_LANG_SCOPE_INSTANCE it is the
 * whole `for` statement, iterable included. Only meaningful after the
 * RECORDING check (velo_lang_typecheck_types): it reads @c rtype, the call
 * stamps and @c resolved_decl. @p program is the checked PROGRAM node.
 *
 * @p why, when non-NULL, receives the first escape found (reason NONE when
 * the result is false).
 *
 * @p carries, when NULL, means the caller copies nothing across the rewind:
 * a scope that would CARRY a binding then escapes (outer-binding). Otherwise
 * the caller copies CARRIED bindings across the rewind: an ITERATION or
 * INSTANCE scope may then write a fresh `str` / `bytes` value to a binding
 * declared outside the region when the binding qualifies (escape.c's
 * carry_type: every binding form of the name in the task is a plain `=` / `+=`
 * / declaration of one `str` or one `bytes` type, it is no parameter; a
 * generator's loop carries too, as a region holding a `yield` is never
 * eligible). A binding or field the region only appends to is carried only by
 * an INSTANCE scope inside no loop of its task, whose one rewind per activation
 * copies it once. @p carries receives them; it is empty when the answer is an
 * escape. A read of a carried name is FRESH and OUTER both, so every other sink
 * of its value is judged as for any value minted in the pass. A `str` FIELD the
 * pass stores carries the same way (escape_carry.c) when its struct is a
 * plain local of the task, bound only to fresh constructions or a fresh
 * factory's result (7.6), whose name is used only for field accesses and as
 * the receiver of CONFINED methods (docs/outer-mutation-rewind-design.md 7.4,
 * whose own `self.f` stores of it count) and named by no lambda.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_on_loop: the loop table's @c carries, which both
 *     backends emit around every rewind of the scope
 *   - escape_trace.c  velo_lang_scope_trace (`--why-not-rewind` names them)
 *   - tests/unit/test_lang_escape.c
 */
bool velo_lang_scope_value_escapes_carrying(const velo_ast_node_t *program,
                                            const velo_ast_node_t *task,
                                            const velo_ast_node_t *scope,
                                            velo_lang_scope_kind_t kind,
                                            velo_lang_escape_why_t *why,
                                            velo_lang_scope_carries_t *carries);

/** Where a task's long-lived stores keep what they store
 *  (docs/memory-management-v3-design.md §2, §2.2). */
typedef enum velo_lang_ll_region {
    /** None: the task's stores into an outer container are escapes. */
    VELO_LANG_LL_NONE,
    /** A REGION ROOT's region, freed with the task's arena. */
    VELO_LANG_LL_TASK,
    /** A CALLED task's region, made per call and ADOPTED at every exit of
     * the call by the arena the call allocates in (natively its chunks
     * are spliced in after that arena's current chunk, velo_arena_adopt;
     * on the VM the frame's strings are appended to the task's string
     * pool), so it lives as long as anything else the call made: the
     * caller's own walk already judges what the call returns or stores
     * outward. A CALL scope adopts it before its rewind. */
    VELO_LANG_LL_CALL,
} velo_lang_ll_region_t;

/**
 * @brief @p task's long-lived region: @c VELO_LANG_LL_TASK for a REGION
 * ROOT, a top-level, non-generic, non-generator task that no `@export`
 * names and that runs only as a task of its own (the entry task or a
 * `spawn` target: no direct call of it, and no other IDENT or ATTR spelling
 * its name anywhere in @p program), whose region then lives exactly as long
 * as its arena; @c VELO_LANG_LL_CALL for any other
 * top-level, non-generic, non-generator task that no `@export` or
 * `@module_task` names and that is not `main`, and for such a method of a
 * non-generic struct whose name no protocol slot shares while some other
 * struct's method of that name may park (an async dispatch's switch takes a
 * method by its name and ctypes, and runs it as a task of its own); its own
 * name is then every call's entry, a dispatch's too, and its signature
 * carries no region; else @c VELO_LANG_LL_NONE. Natively a call of a task
 * that cannot park is a C function the region wraps; one that may park is a
 * child task whose run_fn borrows the region at its first entry and adopts
 * it at its terminate (docs/outer-mutation-rewind-design.md 7.5).
 * READERS (keep this list exact):
 *   - escape_region.c  escape_scope_region (the walk's admission in
 *     escape_store_long_lived and escape_call_lldest), task_takes_ll_dests
 *     (ll_call_memo, velo_lang_task_ll_dests: a callee a call may name
 *     destinations for)
 *   - exit_plan.c  ep_ll_stores (the plan's @c ll_stores, @c ll_per_call)
 */
velo_lang_ll_region_t velo_lang_task_ll_region(const velo_ast_node_t *program,
                                               const velo_ast_node_t *task);

/** A program's region roots, counted for every top-level task by one visit
 *  (velo_lang_region_roots_create). */
typedef struct velo_lang_region_roots velo_lang_region_roots_t;

/**
 * @brief Count, in one visit of @p program, what velo_lang_task_ll_region
 * asks of each top-level task (its calls, spawns and the names spelling
 * it), into a table @p *out the caller owns (velo_lang_region_roots_destroy).
 * @p program is non-NULL. VELO_ERROR_OUT_OF_MEMORY leaves @p *out NULL.
 */
velo_error_code_t velo_lang_region_roots_create(const velo_ast_node_t *program,
                                                velo_lang_region_roots_t **out);

/**
 * @brief Answer velo_lang_task_ll_region and velo_lang_task_may_park for
 * @p roots' program from it on the calling thread until
 * velo_lang_region_roots_destroy: an ask then costs a lookup, not a visit of
 * the whole program, and a top-level task's cancel plan is built once (a
 * method's is built at each ask). The caller
 * promises the program does not change meanwhile (no name, call resolution,
 * spawn, park or item is rewritten): a type check may rewrite it, so install
 * only after the last check, and never let a table outlive the emit that
 * installed it. Installs nest; destroy them in reverse install order. An ask
 * about any other program still visits it. NULL is a no-op.
 */
void velo_lang_region_roots_install(velo_lang_region_roots_t *roots);

/** @brief Uninstall @p roots (the last installed) and free it; NULL-safe. */
void velo_lang_region_roots_destroy(velo_lang_region_roots_t *roots);

/**
 * @brief Is @p n a store whose kept value can go to @p task's long-lived
 * region: `d[k] = v` into a `Dict` whose key is a word or a `str` and whose
 * value is a word, a `str` or a KEPT-AS-IS value (a velo struct, a sum or a
 * protocol value, MM v4 T1), `xs.append(v)` into a `List` of any of those,
 * `s.add(v)` into a `Set` of a word or a `str`, `xs[i] = v` into a `List` of
 * `str` or of a kept-as-is value (the element only: an index store never
 * grows the list), `st.f = v` of a `str` or kept-as-is field of a struct, or
 * `s = s + e` (`s += e`) appending to a `str` ACCUMULATOR, a name of the
 * body (no parameter) set exactly once outside every loop and lambda and
 * otherwise only appended to (so no write strands an old buffer); each
 * into a plain local of @p task's body that no loop or lambda of the body binds
 * (so its value is made outside every pass and lives as long as the task), or,
 * with @p param_receiver, into such a `mut` parameter, or into a container a
 * field path of either reaches (`self.items.append(v)`, `st.a.b = v`; the
 * walk adds that no container on the path was minted in the pass)? The
 * shape only: the region kind and the rewinding loop are the callers'
 * questions, and a
 * parameter receiver is admitted only for a per-call region
 * (@c VELO_LANG_LL_CALL; the walk re-asks without @p param_receiver for a
 * region root, the plan passes it only for a per-call region): the region
 * joins the caller's arena at the call's exit, and a caller pass
 * around the call whose argument outlives it is refused by the caller's own
 * walk (docs/memory-management-v3-design.md §2.2).
 * READERS (keep this list exact):
 *   - escape_region.c  escape_store_long_lived,
 *     velo_lang_store_long_lived_keep
 */
bool velo_lang_store_long_lived_shape(const velo_ast_node_t *task,
                                      const velo_ast_node_t *n,
                                      bool param_receiver);

/** How a long-lived store keeps its value (docs/mm-v4-design.md §5). */
typedef enum velo_lang_store_keep {
    /** No long-lived store: the store is an escape (or a plain one). */
    VELO_LANG_KEEP_NONE,
    /** A word, or a `str` copied into the region (MM v3 S2; placed there
     * when the exit plan's @c ll_placed lists the value, S3). */
    VELO_LANG_KEEP_STR,
    /** A struct, sum or protocol value stored AS IT IS (MM v4 T1): the walk
     * admits it only when the pass minted no part of it; the container's
     * growth and, natively, a sum or protocol element's cell go to the
     * region. An optional or tuple element has no long-lived cell, so the
     * shape never admits one. */
    VELO_LANG_KEEP_SHARED,
    /** A struct constructor at the store, BUILT in the region (MM v4 T2,
     * DEC-MM4-2 (a)): the record is allocated there, each `str` field is
     * copied there, a field the pass did not mint is shared, and a nested
     * constructor argument is built there too (the exit plan's
     * @c ll_placed lists every constructor so built), in the region the
     * store keeps into: a region root's, a per-call region, or a
     * destination's (slice C). */
    VELO_LANG_KEEP_BUILT,
} velo_lang_store_keep_t;

/**
 * @brief How store @p n keeps its value when
 * velo_lang_store_long_lived_shape admits it (same arguments): a struct,
 * sum or protocol value is @c VELO_LANG_KEEP_BUILT when the store's own value
 * operand is a struct constructor (velo_lang_value_built_ctor), else
 * @c VELO_LANG_KEEP_SHARED; any other value is @c VELO_LANG_KEEP_STR;
 * @c VELO_LANG_KEEP_NONE when the shape refuses. The shape only: the walk
 * adds the value's class (escape_region.c's store_value_kept), so the plan
 * lists a SHARED or BUILT store only inside a loop the walk let rewind, or
 * as a destination store (velo_lang_store_dest_param), whose value the walk
 * of each pass reaching it through a call checks there.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_ll_visit (the plan's @c ll_keeps)
 */
velo_lang_store_keep_t
velo_lang_store_long_lived_keep(const velo_ast_node_t *task,
                                const velo_ast_node_t *n, bool param_receiver);

/**
 * @brief Does @p keep store a struct, sum or protocol value as a record the
 * store does not copy (@c VELO_LANG_KEEP_SHARED or @c VELO_LANG_KEEP_BUILT)?
 * Natively such a store mints a sum or protocol element's cell in the
 * long-lived region.
 * READERS (keep this list exact):
 *   - codegen_expr_builtin.c  lower_call_append
 *   - codegen_stmt_lower.c  dict_keep_shared, the List element store arm
 */
bool velo_lang_store_keeps_record(velo_lang_store_keep_t keep);

/** The most parameters a task's destination set covers (one bit each,
 * velo_lang_task_ll_dests). */
#define VELO_LANG_LL_DEST_MAX 16

/**
 * @brief Is @p n a DESTINATION store of @p task (MM v4 slice C,
 * docs/mm-v4-design.md §7.1): a long-lived store
 * (velo_lang_store_long_lived_keep with a parameter receiver) into a `mut`
 * parameter or a field path of one (`self.items.append(v)`), of any keep (a
 * word or `str` copied, a record shared or built)? Returns the parameter's
 * index, else -1. Such a store keeps into the
 * region its caller names for the parameter (its destination), wherever it is
 * in the body: the caller's walk admits a store through a callee only so.
 * READERS (keep this list exact):
 *   - escape_region.c  escape_store_long_lived (a callee frame's store),
 *     velo_lang_task_ll_dests, velo_lang_ll_recv_carried
 *   - exit_plan.c  ep_ll_visit (the plan's @c ll_dests)
 */
int velo_lang_store_dest_param(const velo_ast_node_t *task,
                               const velo_ast_node_t *n);

/**
 * @brief @p task's DESTINATION parameters (DEC-MM4-8 (a)), bit i for
 * parameter i: in a per-call task (@c VELO_LANG_LL_CALL), each `mut`
 * parameter a destination store keeps into (velo_lang_store_dest_param) or
 * a call passes on to a `mut` parameter of a task with a body (whose own
 * destination it may be). Each takes a hidden region from the caller
 * (natively an arena pointer, on the VM a frame index); a call that names
 * none keeps into the task's own per-call region. 0 for any other task, and
 * for a task that may park: its call is a hidden spawn, whose child takes no
 * region from its caller, so its `mut` parameters keep into its own.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_ll_stores (the plan's @c ll_dest_params),
 *     ep_ll_dest_call (each call's destinations)
 *   - escape_region.c  velo_lang_ll_recv_carried
 */
uint16_t velo_lang_task_ll_dests(const velo_ast_node_t *program,
                                 const velo_ast_node_t *task);

/**
 * @brief The callee of @p call that can take destinations, with the argument
 * each of its first VELO_LANG_LL_DEST_MAX parameters is bound to in @p args
 * (NULL where a default fills it): a user task with a body, or a method of a
 * non-generic velo struct called on a receiver of that struct's type (the
 * receiver is parameter 0, `self`). A method called through a protocol or a
 * sum has one entry per satisfier, so it answers NULL, as does any other
 * call.
 * READERS (keep this list exact):
 *   - escape_region.c  escape_call_lldest (the walk's callee frames),
 *     velo_lang_task_ll_dests, velo_lang_ll_recv_carried
 *   - escape_carry.c  recv_method (a carried field's confined methods)
 *   - exit_plan.c  ep_ll_dest_call (the plan's @c ll_calls)
 */
const velo_ast_node_t *
velo_lang_ll_call_args(const velo_ast_node_t *call,
                       const velo_ast_node_t *args[VELO_LANG_LL_DEST_MAX]);

/** A call names no region for a destination parameter: the callee keeps
 * into its own per-call region (velo_lang_ll_dest_source). */
#define VELO_LANG_LL_SRC_NONE (-2)
/** A call names the CALLER's own long-lived region (velo_lang_ll_dest_source).
 */
#define VELO_LANG_LL_SRC_OWN (-1)

/**
 * @brief The region caller @p task names for a callee's destination parameter
 * whose argument is @p a (a name, or a field path read off one): the index
 * of @p task's own destination parameter (@p dest_params) that @p a names,
 * which it forwards; else
 * @c VELO_LANG_LL_SRC_OWN when the call is inside a rewinding pass
 * (@p in_pass) and @p a is the task's root local (a `mut` parameter too
 * with @p param_receiver, a per-call region), whose value lives as long as
 * that region; else @c VELO_LANG_LL_SRC_NONE. The escape walk sets a callee
 * frame's destinations by the same rule.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_ll_dest_call (the plan's @c ll_calls)
 */
int velo_lang_ll_dest_source(const velo_ast_node_t *task,
                             const velo_ast_node_t *a, uint16_t dest_params,
                             bool in_pass, bool param_receiver);

/**
 * @brief Does call @p call keep only CARRIED FIELDS through its parameter
 * @p j (docs/outer-mutation-rewind-design.md 7.4, 7.7): the argument bound
 * to it (a method's receiver for j 0) is a plain name whose fields @p carries
 * (a rewinding loop's) carries, and every destination store the callee makes
 * through that parameter, followed through each call passing it on bare, is
 * a store of one of those fields? The call then names no region for the
 * parameter: the callee keeps in its own per-call region, which lies in the
 * pass, and the loop's carry copies the field across the rewind. False for
 * any other call, and for a callee that forwards the parameter or a field
 * path of it to any other destination.
 * READERS (keep this list exact):
 *   - exit_plan.c  ep_ll_dest_call (the plan's @c ll_calls)
 */
bool velo_lang_ll_recv_carried(const velo_ast_node_t *program,
                               const velo_ast_node_t *call, int j,
                               const velo_lang_scope_carries_t *carries);

/**
 * @brief Is @p v a constructor a @c VELO_LANG_KEEP_BUILT store can build in
 * its long-lived region: a call of a non-generic velo struct's own
 * constructor (flat or dotted; an invariant constructor yields `S ! E`, never
 * a bare struct)? The node's shape only; the walk judges its arguments.
 * READERS (keep this list exact):
 *   - escape_region.c  velo_lang_store_long_lived_keep, ctor_built,
 *     store_value_kept
 *   - exit_plan.c  ep_ll_built (the constructors the plan's @c ll_placed
 *     lists)
 */
bool velo_lang_value_built_ctor(const velo_ast_node_t *v);

/** The stable rule id of @p reason (e.g. "outer-binding"); never NULL. */
const char *velo_lang_escape_reason_id(velo_lang_escape_reason_t reason);

/** A one-line explanation of @p reason; never NULL. */
const char *velo_lang_escape_reason_text(velo_lang_escape_reason_t reason);

/**
 * @brief `--why-not-rewind` (DEC-SP-8): print the verdict of every candidate
 * scope in @p program's declarations of module @p mod_id (0: the main
 * module; tasks and struct/enum methods; generic templates are skipped,
 * their checked clones traced).
 *
 * One line per scope: every `for`/`while` as an ITERATION scope, and every
 * `for` over a generator call additionally as an INSTANCE scope —
 *
 *     scope: <decl>@<line> <for|while> <iteration|instance>: eligible
 *     scope: <decl>@<line> <for|while> <iteration|instance>: escape:
 *         <rule-id> at <decl2>@<line>: <rule text>
 *
 * (the second form on ONE line), each eligible scope followed by one line
 * per binding it carries (velo_lang_scope_value_escapes_carrying) —
 *     carry: <decl>@<line> <for|while>: <name>
 * and, before a declaration's loop rows, its CALL scope's row (a generator
 * has none; velo_lang_call_scope_escapes) —
 *     call: <decl>@<line>: eligible[ (result copied)]
 *     call: <decl>@<line>: escape: <rule-id> at <decl2>@<line>: <rule text>
 * @p program must have been through the recording check. Returns the number
 * of scopes printed.
 */
size_t velo_lang_scope_trace(const velo_ast_node_t *program, uint16_t mod_id,
                             FILE *out);

/**
 * @brief The first loop of @p decl (a task or method with a body) whose scope
 *        refuses its rewind: the `scope:` row `--why-not-rewind` prints as an
 *        escape, in its order; NULL when every loop scope is eligible.
 *        @p why (may be NULL) receives the refusal. Same precondition as
 *        velo_lang_scope_trace.
 */
const velo_ast_node_t *
velo_lang_scope_first_refusal(const velo_ast_node_t *program,
                              const velo_ast_node_t *decl,
                              velo_lang_escape_why_t *why);

/* ------------------------------------------------------- copy classes --- */

/* The crossing edges (velo_lang_cross_edge_t) are the shared crossing
 * table's (velo/lang/crossing.h); the predicate's sinks ask
 * about two of them, VELO_LANG_CROSS_SPAWN_ARG and VELO_LANG_CROSS_CHAN_ELEM.
 */

/** How a value of a static kind crosses an edge, on BOTH backends. */
typedef enum velo_lang_cross_class {
    VELO_LANG_CROSS_WORD,   /**< a machine word: crosses by value */
    VELO_LANG_CROSS_COPIED, /**< deep-copied by BOTH backends */
    VELO_LANG_CROSS_SHARED  /**< at least one backend shares the reference
                               (or the kind is not known to copy) */
} velo_lang_cross_class_t;

/**
 * @brief The kind-level copy-class table (design §3.5).
 *
 * COPIED only where BOTH backends deep-copy: a COPY cell of the shared
 * crossing table (velo/lang/crossing.h), which the VM's spawn
 * snapshot (vm.c's OP_SPAWN), its channel envelope copy
 * (velo_lang_chan_elem_is_byref) and codegen's crossing cells
 * (codegen_cross.c) all read; a native DECLINE is vacuous — the program
 * then never runs natively. An `@extern` handle struct is
 * SHARED on both. A NULL type, an unknown or a gradual kind is SHARED (the
 * conservative answer). Pinned by test_lang_escape's table rows and by the
 * `scope_copy_class_*` parity cases, which observe the copy on both
 * backends.
 */
velo_lang_cross_class_t
velo_lang_cross_class_of(velo_lang_cross_edge_t edge,
                         const struct velo_lang_type *t);

/* ------------------------------------- the interprocedural discipline --- */

/** How deep a must-not-escape walk may recurse into callees. 32 matches the
 * generator gate's cap; no real call chain in the stdlib or examples/ comes
 * close. codegen_gate_escape.c's VELO_CG_ESCAPE_GATE_MAX_DEPTH is this
 * value. */
#define VELO_LANG_ESCAPE_MAX_DEPTH 32

/** What @ref velo_lang_escape_callee_visit decided about entering a callee. */
typedef enum velo_lang_callee_admit {
    VELO_LANG_CALLEE_WALKED,     /**< the body was walked; see @c *escapes */
    VELO_LANG_CALLEE_TRUSTED,    /**< a body-less `@native` task: trusted */
    VELO_LANG_CALLEE_UNRESOLVED, /**< no callee: escape */
    VELO_LANG_CALLEE_EXTERN,     /**< a body-less `@extern`: C code may retain
                                    anything — escape */
    VELO_LANG_CALLEE_CYCLE,      /**< already on the path: an unresolved proof
                                    — escape */
    VELO_LANG_CALLEE_DEPTH       /**< the path is VELO_LANG_ESCAPE_MAX_DEPTH
                                    deep — escape (callers make it LOUD) */
} velo_lang_callee_admit_t;

/** A must-not-escape walk over @p callee's body: true if it found an
 * escape. @p seen / @p nseen is the visited path WITH @p callee pushed. */
typedef bool (*velo_lang_escape_body_fn)(void *ctx,
                                         const velo_ast_node_t *callee,
                                         const velo_ast_node_t **seen,
                                         int nseen);

/**
 * @brief Enter @p callee under the ONE interprocedural discipline of every
 * must-not-escape walk in the tree (codegen's region-slot gate and the
 * scope predicate).
 *
 * In order: a NULL callee is UNRESOLVED; a body-less one is TRUSTED when it
 * is an `@native` task and EXTERN otherwise; a callee already on the visited
 * path @p seen[0..nseen) is a CYCLE (a callee revisited mid-proof has not
 * been proved — the sound answer is escape); a path already
 * VELO_LANG_ESCAPE_MAX_DEPTH deep is DEPTH. Otherwise @p body is called with
 * the path extended by @p callee, its answer is stored in @p *escapes and
 * WALKED is returned. @p *escapes is untouched for every other answer — the
 * caller maps the answer to its own verdict (and decides how loud DEPTH is).
 */
velo_lang_callee_admit_t velo_lang_escape_callee_visit(
    const velo_ast_node_t *callee, const velo_ast_node_t *const *seen,
    int nseen, velo_lang_escape_body_fn body, void *ctx, bool *escapes);

#endif /* VELO_LANG_ESCAPE_H */
