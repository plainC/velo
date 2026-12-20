/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file capture_plan.h
 * @brief The shared CAPTURE PLAN (design in
 *        docs/function-values-design.md §3.3): for every lambda of a checked
 *        program, the set of enclosing locals its body captures.
 *
 * THE PROBLEM IT NAMES. Computing the capture set of a lambda twice
 * (scope-aware in the VM, compiler.c's `lambda_collect_captures`
 * threading a `bound` set through nested lambda parameters and comprehension
 * loop variables) FLAT in the native backend, codegen_types.c's
 * `collect_lambda_caps` asking only "is this name bound anywhere in the
 * enclosing task") makes a nested lambda's parameter or a comprehension
 * variable that shadows an enclosing local a capture on one backend
 * and not the other (an unused `q` in the native env struct,
 * `-Werror=unused-variable`, the gate accepting what the emitter could not
 * compile). Two copies of a rule drift; this plan computes it ONCE, over the
 * CHECKED AST, and both backends read it -- the same shape as exit_plan.h and
 * fault_plan.h (the K3 "lowering plan").
 *
 * THE RULE. A lambda's body is walked as an expression tree. A free
 * identifier is a capture when it is not bound inside the lambda -- not one
 * of its own parameters, not a nested lambda's parameter inside that nested
 * lambda's body, not a comprehension's loop variable inside the
 * comprehension's element / value / filter (its iterable sees the outer
 * scope) -- and it names an ENCLOSING LOCAL. "Enclosing local" is read off
 * the checker's stamps, never re-derived from a scope table of this plan's
 * own: a checked IDENT that reads a local or parameter carries its static
 * type (`rtype`, docs/lang/resolved-ast.md) and no `resolved_decl`; a task
 * used as a value carries `resolved_decl` (the TASK_DECL); a callee naming a
 * task, builtin or constructor, an enum / module base, a type name in a
 * bracket and a KWARG's name are never checked AS values and carry no
 * `rtype`; a `const` is folded away by the checker. Captures are listed in
 * WALK order (first appearance, a comprehension's iterable walked before its
 * element), deduplicated by name -- the order the VM's MAKE_CLOSURE pushes
 * them and the native env struct declares them.
 *
 * ONE CAP, FAILING CLOSED ON BOTH: a lambda capturing more than
 * @ref VELO_LANG_MAX_CAPTURES locals refuses the whole plan (the VM compile
 * and the native emit both report it at the lambda), never a silent
 * truncation at 64.
 *
 * READERS (keep this list exact -- CLAUDE.md's named-predicate rule):
 *   - compiler.c  compile_program_untimed builds one per program that
 *     holds a lambda; compile_lambda emits the capture LOADs and the lambda
 *     chunk's leading locals from the lambda's set (a lambda the plan does
 *     not know is a loud error)
 *   - codegen_program.c  codegen_emit_untimed builds one per program (after
 *     the prune and its re-check); codegen_types_ctype.c  cg_lambda_caps (the
 * one native reader), read by codegen_gate.c's LAMBDA arm (every capture's
 *     ctype), codegen_struct_closure.c's emit_closure_prototypes and
 *     emit_closure_helpers (the env struct, the re-materialised locals, the
 *     `_make` parameters, prototype and definition alike) and
 *     codegen_expr.c's LAMBDA arm (the `_make` call's arguments)
 *   - capture_plan.c  velo_lang_capture_plan_print (`--dump-capture-plan`,
 *     main_lang.c)
 *   - tests/unit/test_lang_capture_plan.c (the shape table, the VM
 *     cross-check against every compiled lambda chunk)
 */
#ifndef VELO_LANG_CAPTURE_PLAN_H
#define VELO_LANG_CAPTURE_PLAN_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/lang/lang_limits.h"
#include "velo/types.h"

struct velo_lang_type;

/** The most locals one lambda may capture (the VM's historical bound; the
 * native env struct and the `_make` parameter list are sized by the set). */
#define VELO_LANG_MAX_CAPTURES 32
_Static_assert(VELO_LANG_MAX_CAPTURES == VELO_LANG_LIMIT_CAPTURES,
               "the capture bound is the checker's limit");

/** One captured local. NOT velo_lang_capture_t: closure.h owns that name
 * (the VM's run-time capture cell). */
typedef struct velo_lang_capture_entry {
    const char *name; /**< Borrowed from the AST, not NUL-terminated. */
    uint32_t name_len;
    /** The first IDENT in the lambda's body that reads it (its position). */
    const velo_ast_node_t *ref;
    /** The local's static type, the checker's stamp on @c ref. */
    const struct velo_lang_type *type;
} velo_lang_capture_entry_t;

/** The capture set of one lambda. */
typedef struct velo_lang_capture_set {
    const velo_ast_node_t *lambda; /**< The LAMBDA node (the key). */
    const velo_ast_node_t *encl;   /**< The TASK_DECL whose body holds it. */
    /** @c encl's STRUCT_DECL / ENUM_DECL when it is a method, else NULL. */
    const velo_ast_node_t *owner;
    const velo_lang_capture_entry_t *caps; /**< First-appearance order. */
    uint32_t count;                        /**< <= VELO_LANG_MAX_CAPTURES. */
} velo_lang_capture_set_t;

/** The capture plan of one program: every lambda's set, in walk order
 * (declaration order -- a monomorphized clone is a declaration of its own --
 * then source order inside a body; an outer lambda before the lambdas
 * nested in it). */
typedef struct velo_lang_capture_plan {
    velo_lang_capture_set_t *sets;
    size_t n_sets;
} velo_lang_capture_plan_t;

/**
 * @brief Build the capture plan of @p program, a CHECKED program (the
 * recording check ran: every lambda carries its `rtype`). Walks every task
 * and method body of every module, generic templates included (a template's
 * capture types may be type variables; each backend resolves them through
 * its own substitution, as it does every other type it reads).
 *
 * @param[out] bad On a refusal, the LAMBDA it names (NULL otherwise, and
 *   on success). May be NULL.
 * @return VELO_SUCCESS with @p *out set (release with
 * @ref velo_lang_capture_plan_destroy); VELO_ERROR_INVALID_ARGUMENT for a
 * NULL @p program / @p out, or for a lambda the checker never stamped (an
 * UNCHECKED program: the plan would otherwise report no captures at all,
 * silently -- it fails closed instead; @p *bad names the lambda);
 * VELO_ERROR_LANG_RUNTIME for a lambda capturing more than
 * VELO_LANG_MAX_CAPTURES locals (@p *bad names it); VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_capture_plan_create(const velo_ast_node_t *program,
                                                velo_lang_capture_plan_t **out,
                                                const velo_ast_node_t **bad);

/** Writes the language's own spelling of @p t where the type record carries
 * it; `func` / `var` / `errunion` / `Array` are placeholders for the kinds
 * whose spelling lives elsewhere. */
void velo_lang_type_spell(const struct velo_lang_type *t, FILE *out);

/** Release @p plan. NULL-safe. */
void velo_lang_capture_plan_destroy(velo_lang_capture_plan_t *plan);

/** The set keyed on @p lambda in @p plan, or NULL (a NULL plan too). */
const velo_lang_capture_set_t *
velo_lang_capture_plan_find(const velo_lang_capture_plan_t *plan,
                            const velo_ast_node_t *lambda);

/**
 * @brief `--dump-capture-plan`: print the sets of every task and struct /
 * enum method of module @p mod_id (0: the main module) that holds a lambda,
 * in declaration order -- a header line per declaration, then one line per
 * lambda in source order:
 *
 *     capture-plan: <decl>@<line>: <n> lambda(s)
 *     lambda: <decl>@<line>:<col> [<count>]: <name>:<type>, ...
 *
 * where `<decl>` is `Struct.method` for a method and, for a generic's
 * monomorphized clone, the clone's mangled name (the template itself holds
 * no checked lambda and is skipped). `<type>` is the capture's static type
 * as the language spells it (`int`, `List[str]`, a struct's name) where the
 * type record carries the spelling; a function type prints `func`, a type
 * variable `var`, a fallible result `errunion`, an array `Array` -- dump
 * placeholders, not language spellings. Returns the number of declarations
 * printed.
 */
size_t velo_lang_capture_plan_print(const velo_lang_capture_plan_t *plan,
                                    uint16_t mod_id, FILE *out);

#endif /* VELO_LANG_CAPTURE_PLAN_H */
