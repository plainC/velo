/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file recursion_plan.h
 * @brief The shared RECURSION PLAN: the calls at which a too-deep call
 *        faults with `call depth exceeded`, read by both backends so the two
 *        fault at the same call of a runaway recursion.
 *
 * The VM counts frames and native code watches its C stack, and the two
 * limits fall at different depths; a cycle through several tasks would then
 * stop at a different call on each backend. So neither checks at every call:
 * both check only at the GUARD POINTS this plan names, the VM against its
 * frame budget, native code against its stack floor (velo/stack_floor.h).
 *
 * A guard point is
 *   - a call the static call graph cannot follow: through a function value,
 *     a method dispatched on a protocol, a sum or a type variable, or a call
 *     handing a function value to a callee with no velo body (a builtin's
 *     `key=`) or to a declaration none of whose parameters takes it, which
 *     can call it back;
 *   - every call in a parameter's or a field's default value, which runs in
 *     the frame of whichever call leaves the argument out;
 *   - a call on a BACK EDGE of a depth-first walk of the static graph plus
 *     its IMPLICIT edges (below), over the tasks and methods in program order
 *     and each body's calls in source order, then its implicit edges.
 *     Removing the back edges leaves the graph acyclic, so every cycle a
 *     program can run passes a check, and between two of them a chain of
 *     calls is at most one call per declaration long;
 *   - every explicit call of a guarded dunder.
 * A call's target is the checker's: a task call's resolved declaration, a
 * method on a struct or enum receiver its type's method of that name; a
 * target with a body that the walk's table does not hold is a guard point
 * (fail closed). A lambda's body counts for the declaration it is written
 * in. A spawn starts a task rather than calling one, so its call is no edge.
 *
 * The runtime calls a user-written `__str__`, `__eq__` or `__hash__` with no
 * CALL node in the source (a print, str(), an f-string, a container's
 * render; a keyed container, a container compare). An IMPLICIT edge runs
 * from a declaration to every such dunder the static type of an operand in
 * its body can reach. Fail closed: an operand counts unless its position
 * only binds, stores, returns or reads a field of it, and a type naming no
 * concrete declaration (a protocol, a type variable, ANY) reaches every
 * dunder. A GUARDED DUNDER is one an implicit back edge enters: it is
 * checked wherever it is entered, native code at its entry, the VM as its
 * sub-VM starts or at the explicit call. The VM's frame budget is one per
 * task, carried into a sub-VM; a nested sub-VM runs on the C stack, so
 * inside one the VM also checks the stack floor at every guard point.
 *
 * OUTSIDE THE PLAN: the compile-time macro VM runs on a thread that sets no
 * stack floor, so a dunder cycle a macro runs is still bounded by nothing
 * but the C stack.
 */
#ifndef VELO_LANG_RECURSION_PLAN_H
#define VELO_LANG_RECURSION_PLAN_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/types.h" /* velo_error_code_t */

struct velo_ast_node;

/** The plan of one program (opaque). */
typedef struct velo_lang_recursion_plan velo_lang_recursion_plan_t;

/**
 * @brief Builds the plan of the checked @p program into @p out (caller owns
 *        it; @ref velo_lang_recursion_plan_destroy).
 * @return VELO_SUCCESS, or VELO_ERROR_OUT_OF_MEMORY with @p out NULL.
 */
velo_error_code_t
velo_lang_recursion_plan_create(const struct velo_ast_node *program,
                                velo_lang_recursion_plan_t **out);

/** @brief Frees @p plan. NULL-safe. */
void velo_lang_recursion_plan_destroy(velo_lang_recursion_plan_t *plan);

/** @brief Is the CALL node @p call a guard point? False for a NULL plan. */
bool velo_lang_recursion_plan_guards(const velo_lang_recursion_plan_t *plan,
                                     const struct velo_ast_node *call);

/** @brief Is the method declaration @p decl a guarded dunder? False for a
 *         NULL plan. */
bool
velo_lang_recursion_plan_guards_dunder(const velo_lang_recursion_plan_t *plan,
                                       const struct velo_ast_node *decl);

/** @brief How many guard points the plan names. */
size_t velo_lang_recursion_plan_count(const velo_lang_recursion_plan_t *plan);

/** @brief How many guarded dunders the plan names. */
size_t
velo_lang_recursion_plan_dunder_count(const velo_lang_recursion_plan_t *plan);

#endif /* VELO_LANG_RECURSION_PLAN_H */
