/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The "no @priority on this declaration" OUT value. A dedicated sentinel
 * OUTSIDE the band range, because bands are SIGNED since the 8-band model
 * (types.h: -4..+3) — the old `-1 = unset` convention silently became
 * VELO_PRIORITY_UTILITY, and every `band >= 0` consumer test silently
 * DROPPED the above-NORMAL bands (measured: `@priority[HIGH]` ignored). */
#define VELO_LANG_META_PRIORITY_NONE (-128)

/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 */

/**
 * @file meta.h
 * @brief domain.velo's meta layer: the `@` compile-time attributes.
 *
 * `@` marks **compile-time evaluation**. An `@attribute` is never executed and
 * never reaches a backend as code — it is interpreted by this layer while the
 * program is being compiled, and what it produces is a compile-time effect: a
 * diagnostic, a piece of task metadata, or (later) generated declarations.
 *
 * The surface has **two forms, told apart by the bracket** — which is the same
 * distinction the language already draws everywhere else, where `[…]` is the
 * compile-time bracket (`List[int]`, `Dict[str, int]`) and `(…)` is the call:
 *
 * - a **decorator**, `@name` / `@name[args]`, *parameterises the declaration it
 *   precedes* (or the module, when written above its docstring);
 * - an **invocation**, `@name(args)`: the compiler **runs it where it is
 *   written**. What that produces depends on where it stands — an **action** in
 *   a statement position produces an EFFECT and nothing else (a diagnostic:
 *   `@compile_error`), while a compile-time **expression** produces a VALUE and
 *   is REPLACED by it (`@typeof(x)` is a type, `@typename(x)` is its name).
 *
 * `@if` / `@elif` / `@else` is the same idea for a statement: its condition is
 * folded here, the live arm is spliced into the enclosing block, and the dead
 * arm is neither type-checked nor emitted.
 *
 * ```python
 * @compile_warning("the matrix backend is unmaintained")
 *
 * @deprecated["use send_v2 instead"]
 * task send(x: int) -> None:
 *     """Send a thing."""
 *     mut n: @typeof(x) = x          # a compile-time TYPE
 *     @if @typeof(x) == int:         # a compile-time CHOICE
 *         n += 1
 *     print(@typename(x))            # folds to the literal "int"
 * ```
 *
 * The layer owns the whole `@` surface: the table of known attributes, their
 * form, their argument rules, and their meaning. Adding an attribute means
 * adding a row to @c g_attrs in meta.c — the lexer, the parser, and the AST
 * already carry an arbitrary `@name[args]` / `@name(args)` (@ref VELO_AST_META,
 * held in a declaration's @c metas list or, for an action, in the program's
 * @c actions list), so nothing below this layer needs to know the form exists.
 *
 * Attributes implemented so far:
 *
 * | Attribute | Form | Effect |
 * |---|---|---|
 * | `@derive[str]` | decorator, on an `enum` | a STR ENUM: each member declares
 * the text `str(v)` renders, instead of `@derive[name]`'s identifier. The value
 * stays the member's ordinal — a str enum is not a `str` |
 * | `@derive[str]` | decorator, on a `struct` | the compiler SYNTHESIZES a
 * `__str__` method that renders the struct as `Name(f0, f1, …)` — so it prints
 * as itself instead of the opaque `#Name`; monomorphized per instantiation for
 * a generic struct |
 * | `@derive[eq]` | decorator, on a `struct` | the compiler SYNTHESIZES a
 * structural `__eq__` method (field-by-field `==`), which makes `==` / `!=` on
 * the struct compare by value instead of by identity — see the `__eq__` dunder
 * below |
 * | `__eq__` (any struct method) | dunder | if a struct declares
 * `def __eq__(self, other: Self) -> bool`, `==` / `!=` on two of its values
 * DISPATCH to it (structural equality) instead of pointer identity. The
 * dispatch is None-safe — `__eq__` is called only when both operands are
 * non-None, so `None == None` is true and a None/non-None pair is false (a
 * recursive struct compares through its None terminator). A side-effecting
 * operand is evaluated more than once by the None guard; bind it to a variable
 * first |
 * | `@deprecated` / `@deprecated["msg"]` | decorator, on a `task` | every call
 * to the task raises a **warning**; the task's `velo_task_info_t` records the
 * deprecation |
 * | `@deprecated` / `@deprecated["msg"]` | decorator, on a **module** | every
 * `from <module> import …` raises a **warning** — once, where the dependency is
 * declared; running the module directly warns once; and every task the module
 * exports records the deprecation in its `velo_task_info_t` (no per-call
 * warning: the fact is stated where it is actionable) |
 * | `@compile_error("msg")` | action | reports @c msg as an **error** where it
 * is written, and the compile stops there |
 * | `@compile_warning("msg")` | action | reports @c msg as a **warning** |
 * | `@compile_note("msg")` | action | reports @c msg as a **note** |
 * | `@typeof(x)` | expression | the static TYPE of @c x |
 * | `@typename(x)` | expression | that type's NAME, as a string literal |
 * | `@has_field(T, "name" [, type])` | expression | whether the type declares
 * that FIELD — optionally of exactly that type — as a bool |
 * | `@has_method(T, "name" [, (params) -> ret])` | expression | whether the
 * type declares that METHOD — optionally of exactly that signature, `self`
 * excluded — as a bool |
 * | `@field_type(T, "name")` | expression | the declared TYPE of that field |
 * | `@field(x, "name")` | expression | the VALUE of that field of @c x — folds
 * to the member access `x.name` |
 * | `@fields(T)` | (compile-time operand) | a struct's field NAMES; legal only
 * as the iterable of an `@for` |
 * | `@compile_assert(cond, "msg")` | action, CHECKED | rejects the program
 * with @c msg unless the compile-time condition holds |
 * | `@if` / `@elif` / `@else` | statement | picks an arm at COMPILE TIME |
 * | `@for f in @fields(T):` | statement | unrolls the body once per field at
 * COMPILE TIME, `f` bound to each field's name as a string literal |
 * | `@sizeof(T)` / `@sizeof(x)` | expression | the STORAGE SIZE in bytes, as an
 * int literal — a scalar's, or a struct's modelled record; also a compile-time
 * condition when compared |
 * | `@align[N]` | decorator, on a `struct` | the record's C11 ALIGNMENT
 * (`_Alignas(N)`) and the boundary its instances are handed out on; N is a
 * power of two and may only RAISE the struct's natural alignment |
 * | `@priority[BAND]` | decorator, on a `task` | the SCHEDULER BAND the task's
 * spawned instances are queued in — the eight signed-ladder bands, `CRITICAL`
 * .. `DEFERRED` (types.h; `NORMAL` the default) |
 *
 * A compile-time expression stands where its RESULT does: `@typeof` and
 * `@field_type` where a type does (an annotation, or an `@if` comparison),
 * `@typename` where a string does, `@has_field` / `@has_method` where a bool
 * does (an `@if` condition, or an ordinary expression). A dead `@if` arm is
 * neither type-checked nor emitted.
 *
 * `@compile_assert` is the one CHECKED action: its condition (the `@if`
 * condition grammar) needs the type environment, so it cannot fire as the file
 * is read the way the diagnostic actions do. The action pass VALIDATES it and
 * passes over it (see the `checked` column in meta.c's table); the type
 * checker evaluates it once signatures exist — and the loader's merge carries
 * checked actions into the merged program (borrowed, like the declarations)
 * precisely so they reach that pass; the fired-where-read diagnostics are not
 * carried.
 *
 * The module docstring is the anchor for a module's attributes: a DECORATOR
 * written ABOVE it decorates the module, one written below decorates the
 * declaration it precedes. An ACTION belongs below it, among the declarations —
 * that slot is defined by what it decorates, and an action decorates nothing.
 *
 * INSIDE A GENERIC BODY a compile-time expression works per instantiation:
 * front-end monomorphization checks each generic body once per instantiation,
 * against its own clone, so inside a clone `T` *is* an int and each clone folds
 * its own answer (`@if @has_field(@typeof(x), "name"):` selects a different arm
 * per T). Only the return-inference pre-pass still walks the generic body
 * abstractly, and there a compile-time expression DECLINES to fold rather than
 * guess.
 *
 * The DECORATOR pass runs as part of the type check — after it, so it never
 * fires on a program that failed to check — which is what puts it on *every*
 * backend's path: an unknown `@attribute` is an error for the VM and the C
 * backend alike, and a deprecation warning is raised identically by both. The
 * ACTION pass (@ref velo_lang_meta_actions) runs at the other end, **before**
 * the check: an action fires as the compiler READS it, so `@compile_error("not
 * supported on this target")` reports that, rather than being buried under the
 * type errors of the stub it guards.
 *
 * The exception to both is the MODULE GRAPH: a merged program keeps each
 * module's declarations but not the modules, so the import sites — and an
 * imported module's own attributes and actions — exist only inside the loader,
 * which calls @ref velo_lang_meta_check_module, @ref velo_lang_meta_actions and
 * @ref velo_lang_meta_warn_module_use per file, as each is read. What an
 * attribute *means* still lives only here.
 */
#ifndef VELO_LANG_META_H
#define VELO_LANG_META_H

#include <stdbool.h>
#include <stddef.h> /* size_t: velo_lang_meta_priority_band_count */ /* uses: bool */
#include <stdint.h> /* uses: uint32_t, int64_t (the ticks= recording) */

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"  /* velo_lang_diag_list_t */
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */
#include "velo/types.h"      /* velo_error_code_t */

/**
 * @brief Run the meta layer's DECORATOR pass over a checked @p program.
 *
 * Validates every `@attribute` written above a declaration (an unknown name, a
 * bad argument, the wrong form, or an attribute on a declaration that cannot
 * carry it is an **error**), then applies what each one means — today: raises a
 * **warning** at every call to a `@deprecated` task. The ACTIONS are not run
 * here; see @ref velo_lang_meta_actions.
 *
 * @param diags Collects the warnings; may be NULL (they are then dropped).
 * @param diag  Receives the first error's detail; may be NULL.
 * @param fail_mod Receives the `mod_id` of the declaration the first error
 *        is on (0 for the main module, or with no error); may be NULL.
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE for a malformed
 *         attribute (@ref VELO_ERROR_OUT_OF_MEMORY on allocation failure).
 */
velo_error_code_t velo_lang_meta_check(const velo_ast_node_t *program,
                                       velo_lang_diag_list_t *diags,
                                       velo_lang_eval_diag_t *diag,
                                       uint16_t *fail_mod);

/** Which compile-time EXPRESSION a `@name(…)` standing in an expression or a
 *  type position is. */
typedef enum {
    VELO_LANG_META_EXPR_TYPEOF,   /**< `@typeof(x)` — the static type of `x`. */
    VELO_LANG_META_EXPR_TYPENAME, /**< `@typename(x)` — that type's name. */
    VELO_LANG_META_EXPR_HAS_FIELD,  /**< `@has_field(T, "name")` — whether the
                                         type declares that field (a bool). */
    VELO_LANG_META_EXPR_HAS_METHOD, /**< `@has_method(T, "name")` — whether the
                                         type declares that method (a bool). */
    VELO_LANG_META_EXPR_FIELD_TYPE, /**< `@field_type(T, "name")` — the
                                         declared type of that field. */
    VELO_LANG_META_EXPR_FIELD,      /**< `@field(x, "name")` — the VALUE of that
                                         field, as a member access. */
    VELO_LANG_META_EXPR_FIELDS,     /**< `@fields(T)` — a struct's field names;
                                         legal only as an `@for` iterable. */
    /** `@is_function(T)` — whether T is a function type. Folds to a bool, so
     *  it stands where `@has_field` does, including an `@if` condition. TRUE
     *  for the opaque `Func` as well: it IS a function type, it merely has no
     *  signature to introspect — which is why the operators that read one
     *  refuse it separately rather than this answering false. */
    VELO_LANG_META_EXPR_IS_FUNCTION,
    /** `@has_signature(T)` — whether T is a function type that carries a
     *  SIGNATURE, i.e. whether the operators that read one will refuse FOR
     *  LACK OF ONE. Folds to a bool, so it stands where `@is_function` does.
     *  (Exact for that axis: `@return_type` and `@parameter_types` test the
     *  same two conditions. `@parameter_types` can still refuse later for a
     *  parameter type with no annotation spelling — a different question,
     *  and one whose error names the parameter.)
     *
     *  This is the GUARD, and `@is_function` cannot be one: that answers TRUE
     *  for the opaque `Func`, which `@return_type` and `@parameter_types` then
     *  refuse, so guarding with it does not make the guarded arm safe. Like
     *  `@has_field` (the pattern it follows), a type that could never qualify
     *  is FALSE rather than an error — so a generic may ask about any `T`
     *  without first establishing that it is a function at all. */
    VELO_LANG_META_EXPR_HAS_SIGNATURE,
    /** `@return_type(T)` — a function type's return type. Folds to a type, so
     *  it stands where `@field_type` does. */
    VELO_LANG_META_EXPR_RETURN_TYPE,
    /** `@parameter_types(T)` — a function type's parameter TYPES. Legal ONLY
     *  as the iterable of an `@for`, like `@fields`: it is not a runtime
     *  value. Unlike a parameter NAME (which exists only when the type came
     *  from a declaration), every function type HAS parameter types, so this
     *  is total over them. The loop variable binds a TYPE, so the body may
     *  compare it (`@if t == int`) or annotate with it. */
    VELO_LANG_META_EXPR_PARAMETER_TYPES,
    VELO_LANG_META_EXPR_SIZEOF, /**< `@sizeof(T)` / `@sizeof(x)` — the
                                     storage size in bytes (an int). */
    /** `@param("name", default)` — a compile-time parameter (param.h). Folded
     *  to a literal before the type check; one the fold did not reach stands
     *  where no parameter may, and the checker refuses it. */
    VELO_LANG_META_EXPR_PARAM,
} velo_lang_meta_expr_t;

/**
 * @brief Validate a @c VELO_AST_META node standing in an EXPRESSION or a TYPE
 *        position, and say which compile-time expression it is.
 *
 * THE SEAM: the meta layer owns the `@` SURFACE — which attributes exist, their
 * form, the positions they may be written in, their arguments — and that is
 * what this validates. What `@typeof` MEANS is the type checker's, because it
 * needs the type environment (an expression's recorded type; a type name's
 * resolution; whether two types are equal), which lives there and only there.
 * The same split the loader already has: it owns the import graph, this layer
 * owns what an attribute means about it.
 *
 * @param out  Set only on success.
 * @param diag Receives the error (unknown name, wrong bracket, wrong position,
 *             bad arguments); may be NULL.
 * @return true if @p meta is a well-formed compile-time expression.
 */
bool velo_lang_meta_expr(const velo_ast_node_t *meta,
                         velo_lang_meta_expr_t *out,
                         velo_lang_eval_diag_t *diag);

/**
 * @brief Is @p name (length @p len) one of `g_attrs`' KNOWN `@` names — the
 *        table meta.c owns, not a user's `@macro` task?
 *
 * The ONE hook the macro system's fall-through needs (docs/macros-design.md
 * DEC-MACRO-8): "a `@` name not in `g_attrs` resolves to a `@macro` task
 * visible from the current module" — so builtins always win, and a program
 * cannot shadow `@typeof` with a same-named macro. The type checker calls
 * this FIRST, before treating an unrecognised `@name(...)` as a macro
 * invocation; if it is already a table attribute, the existing
 * velo_lang_meta_expr / check_attr diagnostics own it exactly as before this
 * existed.
 */
bool velo_lang_meta_attr_known(const char *name, uint32_t len);

/**
 * @brief Fire @p program's compile-time ACTIONS — the `@name(args)` attributes
 *        that decorate nothing, in the order they are written.
 *
 * `@compile_error` / `@compile_warning` / `@compile_note` report their message,
 * verbatim, at the line the attribute stands on. Runs BEFORE the type check (an
 * action fires as the compiler reads it), and per file inside the loader — the
 * merged program carries no actions, since the merge keeps each module's
 * declarations, not the modules.
 *
 * @param path  The file @p program was read from, recorded on the warnings and
 *              notes so a multi-file program attributes each to its own source.
 *              NULL means "the file being compiled".
 * @param diags Collects the warnings and notes; may be NULL (they are dropped).
 * @param diag  Receives an `@compile_error`'s message and position — which the
 *              CALLER reports, the way it reports its other errors (so the
 * error is not entered into @p diags twice). May be NULL.
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE for an
 * `@compile_error` or a malformed action (@ref VELO_ERROR_OUT_OF_MEMORY on
 * allocation failure).
 */
velo_error_code_t velo_lang_meta_actions(const velo_ast_node_t *program,
                                         const char *path,
                                         velo_lang_diag_list_t *diags,
                                         velo_lang_eval_diag_t *diag);

/**
 * @brief Validate one MODULE's own attributes — those the parser lifted onto
 *        its @c VELO_AST_PROGRAM node, from above its docstring.
 *
 * For the module loader: a merged program carries only the *main* module's
 * attributes, so an imported module's are checked here, per file, as it is
 * read.
 *
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE with detail in
 *         @p diag (optional) for an unknown, misplaced, malformed, or
 * duplicated attribute.
 */
velo_error_code_t velo_lang_meta_check_module(const velo_ast_node_t *program,
                                              velo_lang_eval_diag_t *diag);

/**
 * @brief Raise the warning for a *use* of module @p module (its
 *        @c VELO_AST_PROGRAM node) at @p line / @p col, if it is `@deprecated`.
 *
 * For the module loader, which owns the import graph: @p name is the imported
 * module's name as written in the `from <name> import …` being warned about,
 * and
 * @p in_path is the file that import is IN — which is not necessarily the file
 * being compiled (an imported module may itself import a deprecated one), so
 * the warning is attributed to where it really is. A module that is not
 * deprecated raises nothing.
 *
 * @return false only on allocation failure.
 */
bool velo_lang_meta_warn_module_use(const velo_ast_node_t *module,
                                    const char *name, uint32_t name_len,
                                    const char *in_path, uint32_t line,
                                    uint32_t col, velo_lang_diag_list_t *diags);

/**
 * @brief Raise the warning for an import of a RENAMED module: @p old_name
 *        (as written, @p old_len bytes) now lives at @p new_name and the old
 *        name is removed in release @p removed_in. The `@deprecated` class
 *        (a WARNING, so `--warnings-as-errors` builds fail until migrated),
 *        raised once per import statement, at @p line / @p col of the file
 *        @p in_path the import is in. The advice matches the import's form:
 *        `from gpu.cuda import ...` for a `from` import (@p from_form),
 *        `from gpu import cuda` for an `import`, or `import velo.core as
 *        velo` when the old name is the new path's parent package (a `from`
 *        form would rebind its qualified uses).
 *
 * @return false only on allocation failure.
 */
bool velo_lang_meta_warn_module_renamed(const char *old_name, uint32_t old_len,
                                        const char *new_name,
                                        const char *removed_in, bool from_form,
                                        const char *in_path, uint32_t line,
                                        uint32_t col,
                                        velo_lang_diag_list_t *diags);

/**
 * @brief Is @p action (a validated `@name(args)` in the PROGRAM's `actions`
 *        list) a CHECKED action — one whose meaning needs the type environment,
 *        so the type checker's own pass evaluates it rather than
 *        @ref velo_lang_meta_actions firing it where it is read?
 *
 * For the checker (which evaluates exactly these) and the loader's merge
 * (which carries exactly these into the merged program — a fired-where-read
 * diagnostic must NOT be carried, or it would fire twice). Today the checked
 * set is `@compile_assert`.
 */
bool velo_lang_meta_action_checked(const velo_ast_node_t *action);

/**
 * @brief The `@deprecated` message on @p decl, if any — a task declaration, or
 *        a @c VELO_AST_PROGRAM node (the module itself).
 *
 * @return The message lexeme (a borrowed, quote-included string-literal slice
 *         into the source, with @p *out_len its length) when it carries
 *         `@deprecated["msg"]`; a non-NULL empty slice (@p *out_len == 0) for a
 *         bare `@deprecated`; and NULL when it is not deprecated at all. The
 *         three cases are distinct — a bare `@deprecated` still deprecates.
 */
const char *velo_lang_meta_deprecated(const velo_ast_node_t *decl,
                                      uint32_t *out_len);

/**
 * @brief The `@abi[prefix="…"]` C symbol prefix @p program declares, if any.
 *
 * The one knob a module has over the names its emitted C carries: every symbol
 * the C backend mints out of a user declaration opens with this instead of the
 * default @c velo_user_ (@ref VELO_MANGLE_USER_PREFIX). It exists because that
 * default is a FLAT namespace across units — two emitted modules each with a
 * top-level `task helper` both defined @c velo_user_helper and would not link.
 *
 * @param program A @c VELO_AST_PROGRAM node; on a merged program these are the
 *        MAIN module's attributes, the only copy that means anything (an
 *        imported module's is refused by the loader).
 * @param out_len Receives the value's length. Set to 0 when the result is NULL.
 * @return A borrowed, quote-STRIPPED slice into the source — never empty —
 *         or NULL when the module declares no prefix and the default stands.
 *
 * The value is VALIDATED by the checker (@ref velo_lang_meta_check), so a
 * caller that type-checked first may use the result verbatim. It is validated
 * there rather than here so that the VM refuses a bad prefix identically,
 * despite never reading one — the backends share a checker and must agree on
 * which programs compile.
 */
const char *velo_lang_meta_abi_prefix(const velo_ast_node_t *program,
                                      uint32_t *out_len);

/**
 * @brief The most fields `@edges[…]` may name.
 *
 * An edge is a field of the struct's OWN type, so this bounds how many
 * self-references one struct declares as traversable — not its field count,
 * which is unbounded. A shape needing more than this is not a tree or a graph
 * node; it is a table.
 */
#define VELO_LANG_MAX_ITER_EDGES 32

/**
 * @brief The `@edges[a, b, …]` declaration on @p sdecl, or NULL when it has
 *        none.
 *
 * Names WHICH self-typed fields are traversal edges, and in what ORDER they
 * are walked. Without it every self-typed field is inferred to be an edge,
 * which silently walks a `parent` back-pointer — turning "iterate this
 * subtree" into "iterate the whole tree".
 *
 * The surface (position, arity, bare identifiers) is validated here; whether
 * each name RESOLVES to a field, and whether that field is a self-edge at all,
 * needs the type environment and so belongs to the checker — the same split
 * @ref velo_lang_meta_derives draws for `@derive`'s targets.
 *
 * @param sdecl A @c VELO_AST_STRUCT_DECL.
 * @return The `@edges` @c VELO_AST_META node (its @c items are the field-name
 *         IDENTs, in the order WRITTEN — which is the walk order, and is
 *         exactly what field declaration order is not), or NULL.
 */
const velo_ast_node_t *velo_lang_meta_edges(const velo_ast_node_t *sdecl);

/** Which methods a `@derive[…]` on a struct asks the compiler to synthesize —
 *  a bitmask, so `@derive[str, eq]` is the OR of the targets. */
typedef enum {
    /** DUAL-PURPOSE, by position: on a STRUCT, a synthesized `__str__`
     *  rendering method; on an ENUM, a STR ENUM — each member declares the text
     *  `str(v)` renders. The two never collide because the struct and enum
     *  derive loops are separate (velo_lang_meta_derives vs
     *  velo_lang_meta_enum_derives). */
    VELO_LANG_META_DERIVE_STR = 1u << 0,
    VELO_LANG_META_DERIVE_EQ =
        1u << 1, /**< a structural `__eq__` equality method. */
    VELO_LANG_META_DERIVE_ITER =
        1u << 2, /**< an `__iter__` object-graph traversal method. */
    /** Modifier on `iter`: emit the traversal in POSTorder (children before the
     *  node) rather than the default preorder. Never set without
     *  @ref VELO_LANG_META_DERIVE_ITER — an order word alone is rejected. */
    VELO_LANG_META_DERIVE_POSTORDER = 1u << 3,
    /** Modifier on `iter`: walk the edges as a TREE, dropping the visited set
     *  a graph walk keeps. Faster and allocation-free, but it does not
     *  terminate on a cyclic graph — so cycle-safe GRAPH is the default and
     *  this is the explicit opt-out. Never set with
     *  @ref VELO_LANG_META_DERIVE_GRAPH. */
    VELO_LANG_META_DERIVE_TREE = 1u << 4,
    /** Modifier on `iter`: the DEFAULT cycle-safe graph walk, named
     *  explicitly. Carries no behaviour of its own — it exists so the intent
     *  can be written down, and so `tree, graph` is a detectable conflict. */
    VELO_LANG_META_DERIVE_GRAPH = 1u << 5,
    /** Modifier on `iter`: the DEFAULT preorder, named explicitly. Like
     *  @ref VELO_LANG_META_DERIVE_GRAPH it carries no behaviour of its own —
     *  it exists so the intent can be written down, and so `preorder,
     *  postorder` is a detectable conflict. */
    VELO_LANG_META_DERIVE_PREORDER = 1u << 6,
    /** Modifier on `iter`: walk BREADTH-first (level order) instead of the
     *  default depth-first. With `postorder` this becomes reverse level order —
     *  deepest level first — which still satisfies "a node after everything
     *  below it". Never set with @ref VELO_LANG_META_DERIVE_DFS. */
    VELO_LANG_META_DERIVE_BFS = 1u << 7,
    /** Modifier on `iter`: the DEFAULT depth-first walk, named explicitly.
     *  Carries no behaviour of its own — it exists so the intent can be written
     *  down, and so `dfs, bfs` is a detectable conflict. */
    VELO_LANG_META_DERIVE_DFS = 1u << 8,
    /** ENUM target: a hidden `<Enum>___I___name<mod>(v) -> str` task returning
     *  the member's NAME; the checker rewrites `str(v)` on the enum to call it
     *  (so f-strings and print(str(v)) render names). The trailing module id
     *  is load-bearing — the task is `derived`, so it is reachable from every
     *  module by its flat name, and two modules each deriving a same-named
     *  enum would otherwise mint ONE task. Also an enum target; `str` is the
     *  other. */
    VELO_LANG_META_DERIVE_NAME = 1u << 9,
    /** STRUCT target: a structural `__hash__` folding hash(self.f) over the
     *  fields — the hashing half of the set-element contract (pair it with
     *  `eq`). Fields must be hashable scalars (int/bool/char/enum/str); a float
     *  or a by-reference field is rejected, as it is for a set element. */
    VELO_LANG_META_DERIVE_HASH = 1u << 10,
    /** STRUCT, ENUM and SUM target: `T.from_json(v, strict=False)`,
     *  `json.decode[T]`, `json.encode` and `x.to_json()`
     *  (typecheck_derive_json.c). */
    VELO_LANG_META_DERIVE_JSON = 1u << 11,
    /** STRUCT, ENUM and SUM target: `T.from_toml(v, strict=True)`,
     *  `toml.decode[T]` and `toml.load[T]` (typecheck_derive_toml.c). */
    VELO_LANG_META_DERIVE_TOML = 1u << 12,
    /** STRUCT and ENUM target: `T.from_csv(row, cols)`, `csv.bind[T]`,
     *  `csv.decode[T]`, `csv.decode_rows[T]`, `csv.header[T]`,
     *  `csv.encode` and `x.to_csv()`; an enum is a cell type
     *  (typecheck_derive_csv.c). */
    VELO_LANG_META_DERIVE_CSV = 1u << 13,
    /** `@unique` on an enum — not a derive target but an enum CONSTRAINT:
     *  no two members may share a value (an explicit `= N` alias is rejected).
     *  It rides in the mask @ref velo_lang_meta_enum_derives reports (high
     *  bits, away from the derive targets) so one walk validates and reports
     *  every enum decorator; the checker owns the value comparison, the same
     *  split every table row draws. */
    VELO_LANG_META_ENUM_UNIQUE = 1u << 16,
    /** `@flags` on an enum — a BIT-SET enum: auto-numbering is powers of two
     *  (the parser bakes it, where member values live), the bitwise ops
     *  `|`/`&`/`^`/`~` stay in the enum type, and `f in x` tests membership
     *  (`(x & f) == f`). The checker forbids negative member values (a
     *  negative bit pattern would poison the `~` mask). Same mask ride as
     *  @ref VELO_LANG_META_ENUM_UNIQUE. */
    VELO_LANG_META_ENUM_FLAGS = 1u << 17,
} velo_lang_meta_derive_t;

/**
 * @brief Validate a struct's `@derive` decorator(s) and report which methods it
 *        asks the compiler to synthesize.
 *
 * The meta layer owns the `@` SURFACE, so this validates the struct's whole
 * @c metas list (each attribute against the table at the struct position, its
 * form, and its arguments) and, for `@derive`, that every argument is a known
 * derive target. It does NOT build the methods — that needs the type
 * environment (field types), so the checker's synthesis pass does it, the same
 * split `@typeof` draws. Mirrors @ref velo_lang_meta_deprecated: a scan of the
 * decl's attributes, with meaning owned here.
 *
 * @param sdecl A @c VELO_AST_STRUCT_DECL.
 * @param out   Receives the OR of the requested @ref velo_lang_meta_derive_t
 *              targets — 0 when the struct carries no `@derive`.
 * @param diag  Receives the first error (unknown attribute, wrong form or
 *              position, a bad or unknown derive target, a duplicate); may be
 *              NULL.
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE for a malformed
 *         attribute.
 */
/** @ref velo_lang_meta_derives for an ENUM declaration: `@derive` (targets
 *  `name`, `str`, `json`, `toml` and `csv`), the argless `@unique`
 *  (@ref VELO_LANG_META_ENUM_UNIQUE) and `@flags` may decorate an enum; the
 *  mask carries them all. */
velo_error_code_t velo_lang_meta_enum_derives(const velo_ast_node_t *edecl,
                                              uint32_t *out,
                                              velo_lang_eval_diag_t *diag);

/** @ref velo_lang_meta_derives for a SUM declaration (`type S = A | B`):
 *  `@derive` is the one attribute, and `json`
 *  (@ref VELO_LANG_META_DERIVE_JSON) and `toml`
 *  (@ref VELO_LANG_META_DERIVE_TOML) its targets. */
velo_error_code_t velo_lang_meta_sum_derives(const velo_ast_node_t *sumdecl,
                                             uint32_t *out,
                                             velo_lang_eval_diag_t *diag);

/** How `str(e)` -- and so an f-string hole, `print(e)`, and the
 *  element of a printed container -- renders an enum value. */
typedef enum {
    VELO_ENUM_STR_NONE = 0, /**< Not an enum declaration. */
    VELO_ENUM_STR_METHOD,   /**< A hand-written `__str__` in the enum body. */
    VELO_ENUM_STR_NAME_TASK /**< The minted `<Enum>___I___name<mod>` task:
                                 `@derive[name]` / `@derive[str]`, else the
                                 default text `Color.GREEN`. */
} velo_enum_str_form_t;

/** THE ONE PREDICATE for "which form renders this enum": the checker's
 *  print/str rewrite, the VM's render descriptor (compiler.c
 *  render_desc_of, read by render.h's walker) and the C backend's container
 *  render all ask it, so they cannot disagree.
 *  The derive and a hand-written `__str__` are mutually exclusive,
 *  so the answer is unambiguous. Quiet: a malformed attribute list reads as
 *  no derive (the decorator pass reports it). @p edecl may be NULL (NONE). */
velo_enum_str_form_t velo_lang_enum_str_form(const velo_ast_node_t *edecl);

velo_error_code_t velo_lang_meta_derives(const velo_ast_node_t *sdecl,
                                         uint32_t *out,
                                         velo_lang_eval_diag_t *diag);

/** What a struct method's decorators declare (@ref
 * velo_lang_meta_method_attrs).
 */
enum {
    VELO_LANG_META_METHOD_PROPERTY = 1u << 0, /**< `@property` */
    VELO_LANG_META_METHOD_STATIC = 1u << 1,   /**< `@staticmethod` */
};

/** Validate a struct method's decorators (each must be a method decorator,
 *  at most once) and OR their VELO_LANG_META_METHOD_* bits into @p out. */
velo_error_code_t velo_lang_meta_method_attrs(const velo_ast_node_t *method,
                                              uint32_t *out,
                                              velo_lang_eval_diag_t *diag);

/**
 * @brief Read a task's `@priority[BAND]` decorator: the scheduling band its
 *        spawned instances are queued in.
 *
 * The band names are the meta layer's own (the eight signed-ladder names,
 * mapping
 * to @ref velo_task_priority_t), so nothing here needs the type environment —
 * unlike `@align`, this attribute has no checker half. The same names are
 * spelled again as the `TaskPriority` enum of the `velo.core` stdlib module,
 * which a spawn site and `set_priority` take; a test pins all three name sets
 * against each other.
 *
 * @param task A @c VELO_AST_TASK_DECL.
 * @param out  Receives the band as a @ref velo_task_priority_t value, or
 *             @ref VELO_LANG_META_PRIORITY_NONE when the task carries no
 *             `@priority` (bands are signed, so -1 is a REAL band —
 *             UTILITY — never the sentinel).
 * @param diag Receives the first error; may be NULL.
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE for a malformed
 *         argument.
 */
velo_error_code_t velo_lang_meta_priority(const velo_ast_node_t *task, int *out,
                                          velo_lang_eval_diag_t *diag);

/** How many scheduling bands `@priority` accepts (@ref
 *  velo_lang_meta_priority_band_name enumerates them). For the test that pins
 *  this name set against the engine's enum and the stdlib's. */
size_t velo_lang_meta_priority_band_count(void);

/** The @p i-th band `@priority` accepts: its velo spelling, and (via @p band,
 *  when non-NULL) its @ref velo_task_priority_t value. NULL past the end. */
const char *velo_lang_meta_priority_band_name(size_t i, int *band);

/** The largest alignment `@align` accepts: a POLICY ceiling, not a limit
 *  anything enforces. C11 sets no bound on a fundamental alignment, and the
 *  arenas do not fail on a wild one either — velo_arena__grow_aligned reserves
 *  `size + align - 1`, so an over-cap request would simply malloc an oversized
 *  chunk. What it would waste is real, though, and the tighter of the two
 *  arenas is not the per-scheduler one: a task-boundary copy mints into a
 *  REGION arena, whose chunk is @ref VELO_CONFIG_REGION_CHUNK_SIZE (512) —
 *  already smaller than an `@align[512]` request. A page is 8x that, and well
 *  past anything a cache line or a vector register (64 each) asks for. */
#define VELO_LANG_META_ALIGN_MAX 4096

/**
 * @brief Read a struct's `@align[N]` decorator: the alignment its record is
 *        given and its instances are handed out on.
 *
 * The meta layer owns the `@` surface, so this validates what N may BE — an
 * integer literal, a positive power of two (C11 6.7.5p3), within @ref
 * VELO_LANG_META_ALIGN_MAX. What it may not be is decided elsewhere: that N is
 * at least the struct's NATURAL alignment needs the field types, and C11
 * forbids `_Alignas` weakening an alignment, so the CHECKER owns that half —
 * the same split `@derive` and `@extern` draw.
 *
 * @param sdecl A @c VELO_AST_STRUCT_DECL.
 * @param out   Receives N, or 0 when the struct carries no `@align`.
 * @param diag  Receives the first error; may be NULL.
 * @return @ref VELO_SUCCESS, or @ref VELO_ERROR_LANG_TYPE for a malformed
 *         argument.
 */
velo_error_code_t velo_lang_meta_align(const velo_ast_node_t *sdecl,
                                       uint32_t *out,
                                       velo_lang_eval_diag_t *diag);

/** `runtime=` dispatch class of a function `@extern`. The
 *  default — no declaration — is today's contract: called inline,
 *  assumed cheap. The declarations exist for calls that would stall a
 *  cooperative scheduler thread. */
typedef enum {
    VELO_LANG_EXTERN_RT_INLINE = 0, /**< undeclared: inline, assumed cheap */
    VELO_LANG_EXTERN_RT_COMPLEX,    /**< runtime="complex": long-running —
                                       dispatched to a dedicated scheduler,
                                       the caller parks on the result (S6) */
    VELO_LANG_EXTERN_RT_NORETURN,   /**< runtime="noreturn": a mainloop
                                       runner that keeps its dedicated
                                       scheduler forever; the call yields
                                       None immediately */
} velo_lang_extern_runtime_t;

/** The spelling of the struct decorator that refuses `.copy()` (DEC-NOCOPY-1,
 *  R248): the one place it is written, read by the g_attrs row, by
 *  @ref velo_lang_meta_nocopy and by the checker's messages. */
#define VELO_LANG_META_NOCOPY "nocopy"

/**
 * @brief Does @p sdecl carry the no-copy decorator (@ref
 *        VELO_LANG_META_NOCOPY)? Such a struct owns state no second struct
 *        may share (a native stream's buffer), so the checker refuses a
 *        shallow `.copy()` of it and of any type that holds it.
 * @param sdecl A @c VELO_AST_STRUCT_DECL; anything else answers false.
 */
bool velo_lang_meta_nocopy(const velo_ast_node_t *sdecl);

/** A resolved `@extern` binding: the C header to `#include`, the C symbol name,
 *  and (for a function) the shared library the VM dlopens. Each is a borrowed,
 *  quote-included string-literal slice into the source. */
typedef struct {
    const char *header; /**< `header="..."` — the C header. NULL for a
                           coroutine (bound to a module, not a C header). */
    uint32_t header_len;
    const char *name; /**< `name="..."` — the C symbol/type name, or (coroutine)
                         the module's task-entry name. */
    uint32_t name_len;
    const char *lib; /**< `lib="..."` — the library; NULL for a struct /
                        coroutine. */
    uint32_t lib_len;
    bool coroutine;     /**< `coroutine=True` — a spawn-service module task
                           (velo_module_spawn_v), not a blocking C call. */
    bool borrows;       /**< `borrows=True` — the C function reads its arguments
                           during the call only and keeps no pointer into them, so
                           a loop pass may give back what it passed (escape.c). */
    bool contained;     /**< `contained=True` — the C function's effects stay
                           inside the process, so a World (velo/world.h) lets
                           it run; any other `@extern` call there faults. */
    const char *module; /**< `module="..."` — the registered module a coroutine
                           task lives in; NULL when not a coroutine. */
    uint32_t module_len;
    velo_lang_extern_runtime_t runtime; /**< `runtime=` dispatch class;
                                           INLINE when undeclared. Function
                                           externs only — rejected on a
                                           struct and on a coroutine. */
    const char *free_fn; /**< `free="..."` — the C symbol that releases a
                            TRANSFER-FULL result after the wrapper's copy
                            (T-CAP a: PQfreemem, g_free, free). NULL =
                            the result is borrowed (transfer-none), the
                            default. Function externs with a `str` C
                            return only — the checker enforces the
                            return half. Resolved default-namespace-
                            first (see extern_ffi.h). */
    uint32_t free_fn_len;
    const char *emit_cast; /**< `emit_cast="..."` — the C FUNCTION-POINTER
                              type name the call site casts the Emit stub
                              to (GObject types every signal handler as
                              GCallback, and ISO C cannot spell "the type
                              of parameter N" — the binding author can,
                              exactly as name= spells the symbol; GI 7b).
                              NULL = no cast (the GSourceFunc case, whose
                              slot type IS the stub's). Function externs
                              with an Emit parameter only — the checker
                              enforces the pairing. Quote-included slice,
                              like every string key here. */
    uint32_t emit_cast_len;
    int64_t ticks;         /**< `ticks=<int>` declared cost bound for a
                              ~constant-time extern; 0 = undeclared.
                              Informational in v1 (recorded, surfaced by
                              reflection, assertable later); mutually exclusive
                              with `runtime=` — a declared constant cost
                              contradicts "long-running". */
    const char *array_len; /**< `array_len="..."` — NAMES the C function's
                              length parameter coupled to this binding's ONE
                              `List[u8]` parameter (T-CAP c): a
                              counted C array (`f(const T *data, gsize
                              length)`) binds as `List[T]` with the length
                              AUTO-SUPPLIED from the list's own count — the
                              declaration OMITS the length parameter
                              entirely, and the length crosses as an EXTRA
                              C argument the marshaller/wrapper inserts
                              immediately after the array pointer (by
                              construction: the generator only ever emits
                              this shape when GI records the length
                              parameter adjacent to the array one). Purely
                              documentary today — v1 supports exactly one
                              counted-array parameter per declaration and
                              only its `u8` element width (`guint8`/
                              `uint8_t`); the checker enforces the pairing
                              (see check_extern_task). NULL = no counted
                              array. Function externs only — rejected on a
                              struct and on a coroutine, like free= /
                              emit_cast=. Quote-included slice, like every
                              string key here. */
    uint32_t array_len_len;
} velo_lang_meta_extern_t;

/**
 * @brief Validate a declaration's `@extern` decorator and resolve its keys.
 *
 * Mirrors @ref velo_lang_meta_deprecated / @ref velo_lang_meta_derives: the
 * meta layer owns the `@` surface, so this reads the decl's `@extern` and
 * enforces the PER-POSITION required keys — `header` and `name` always; `lib`
 * is required for a function (a body-less task, the symbol to dlopen) and
 * REJECTED on a struct (an opaque handle names a C type, not a dlopen'd
 * symbol). It does NOT decide what the binding means to the type system (the
 * opaque handle type, the foreign signature) — that needs the type environment
 * and is the checker's, the same split `@derive` draws.
 *
 * @param decl A @c VELO_AST_STRUCT_DECL or @c VELO_AST_TASK_DECL that carries
 * an
 *             `@extern` (the caller has already established it is extern).
 * @param out  Receives the resolved keys (borrowed source slices); zeroed
 * first.
 * @param diag Receives the first error (a missing or forbidden key); may be
 * NULL.
 * @return @ref VELO_SUCCESS, @ref VELO_ERROR_LANG_TYPE for a bad key set, or
 *         @ref VELO_ERROR_INVALID_ARGUMENT if @p decl carries no `@extern`.
 */
velo_error_code_t velo_lang_meta_extern(const velo_ast_node_t *decl,
                                        velo_lang_meta_extern_t *out,
                                        velo_lang_eval_diag_t *diag);

/**
 * @brief True when @p program still binds `subprocess` after pruning, so its
 *        run needs a launcher before the schedulers start.
 *
 * Read by both backends: the VM asks at the run, the C generator emits
 * VELO_CG_MAIN_SUBPROCESS for the driver.
 */
bool velo_lang_meta_program_spawns(const velo_ast_node_t *program);

/**
 * @brief Is @p decl an `@extern` handle VIEW — a BODIED struct whose
 *        `name=` ends in `*`?
 *
 * The same starred spelling that makes a body-less `@extern` struct an
 * opaque handle makes a bodied one a handle with READ-ONLY field views:
 * the C side owns the pointee, velo reads fields through the pointer
 * (each field name equals its C member name, the transparent-struct
 * contract). The checker normalizes a view to `flag = true` at its
 * entry, so every backend site that keys "handle" on the flag treats it
 * as the pointer it is; this predicate is the ONE spelling of the
 * shape, read by that normalizer and the view validator.
 *
 * Shape only — a `name="T **"` is view-SHAPED (this returns true) and
 * then refused by the validator, which beats the silent transparent
 * classification an unclaimed spelling would get.
 */
bool velo_lang_extern_struct_is_view(const velo_ast_node_t *decl);

/** @brief Does @p decl carry a `@native` attribute at all?
 *
 * PRESENCE, not validity — and the distinction is load-bearing. Routing the
 * checker on @ref velo_lang_meta_native_index instead sends a MALFORMED
 * `@native` (an unknown module/name) to the `@extern` validator, which then
 * complains about missing `@extern` keys: an error about the wrong attribute
 * entirely. Caught by the negative tests, which is what they are for. */
bool velo_lang_meta_is_native(const velo_ast_node_t *decl);

/** True if @p decl carries `@module_task`: an entry of its own under
 *  `--emit-module`. NULL is false. */
bool velo_lang_meta_is_module_task(const velo_ast_node_t *decl);

/** True if @p decl carries `@test`: a test `velo --test` runs, dropped by
 *  the loader from every other load. NULL is false. */
bool velo_lang_meta_is_test(const velo_ast_node_t *decl);

/** The value of @p decl's `@test[deadline=...]` (a duration literal, or the
 *  None literal for no bound), or NULL when it names none (the runner's
 *  default applies). Meaningful only after the
 *  surface pass admitted the attribute. NULL @p decl is NULL. */
const velo_ast_node_t *
velo_lang_meta_test_deadline(const velo_ast_node_t *decl);

/** The size literal of @p decl's `@test[memory=...]` (@p vm false: the
 *  native run's budget) or `@test[memory_vm=...]` (@p vm true: the VM run's),
 *  or NULL when it names none (that run is unbounded; DEC-TEST-41, -42).
 *  Meaningful only after the surface pass admitted the attribute. NULL @p decl
 *  is NULL. */
const velo_ast_node_t *velo_lang_meta_test_memory(const velo_ast_node_t *decl,
                                                  bool vm);

/** A task's `@facts[...]` contract: each fact it names and the value the
 *  compiler must find (docs/testing-dream.md T16). */
typedef struct velo_lang_facts_contract {
    const velo_ast_node_t *at; /**< the `@facts` attribute, or NULL: none */
    bool has_parks;
    int64_t parks; /**< `parks=N`: the task's park points number N */
    bool has_native;
    bool native; /**< `native=`: the C backend lowers it, or declines it */
    bool has_rewinds;
    bool rewinds; /**< `rewinds=`: no loop of it refuses its rewind, or one
                     does */
    bool has_uses;
    unsigned uses; /**< `uses=`: the VELO_NAT_USES_* classes it may reach,
                      0 for `none` */
    bool has_fails;
    /** `fails=`: the error types it may fail with, an upper bound: a name or
     *  a LIST of names, `none` alone for none. */
    const velo_ast_node_t *fails;
} velo_lang_facts_contract_t;

/**
 * @brief Read @p task's `@facts[...]` into @p out (`out->at` NULL when it
 *        carries none).
 *
 * The meta layer's half: the values. `parks=` a count, `native=` and
 * `rewinds=` True or False, `uses=` `none`, one capability class
 * (velo/lang/uses.h) or a list of them, `fails=` `none`, one error type or
 * a list of them. Whether each fact HOLDS is
 * velo_lang_facts_check's (velo/lang/facts.h), which needs the passes.
 * @return VELO_SUCCESS, or VELO_ERROR_LANG_TYPE with @p diag set: no fact
 *         named, an unknown class, `none` in a list.
 */
velo_error_code_t velo_lang_meta_facts(const velo_ast_node_t *task,
                                       velo_lang_facts_contract_t *out,
                                       velo_lang_eval_diag_t *diag);

/** @brief Does @p decl carry an `@export` attribute (EMB1)?
 *
 * PRESENCE, and it is the ONE spelling of that fact for its three readers: the
 * checker (which validates the exported signature against the `@extern` scalar
 * whitelist), the `--emit-lib` gate (which refuses a task with no plain C
 * symbol), and the emitter (which writes the wrapper AND the generated
 * header's declaration from it). A second spelling anywhere is a header that
 * declares what the translation unit does not define. */
bool velo_lang_meta_is_export(const velo_ast_node_t *decl);

/** @brief The built-in registry index a `@native` task declaration binds to,
 *  or -1 when @p decl carries no (well-formed) `@native`. The single source
 *  for that binding: the checker validates through it, the VM compiler emits
 *  VELO_OP_CALL_NATIVE with it, and the C backend emits the row's `cname`. */
int velo_lang_meta_native_index(const velo_ast_node_t *decl);

/**
 * @brief Whether @p decl is a coroutine `@extern` — a body-less task carrying
 *        `@extern[..., coroutine=True]` (a spawn-service module task, spawned
 *        via velo_module_spawn_v rather than called as a blocking C symbol).
 *
 * The one predicate both backends and the checker share to recognise one, so
 * the "body-less task + coroutine key" convention lives in a single place.
 * False for a struct, a bodied task, or a blocking `@extern`.
 */
bool velo_lang_meta_is_coroutine_extern(const velo_ast_node_t *decl);

/**
 * @brief Whether @p decl is a borrowing `@extern`: a body-less task carrying
 *        `@extern[..., borrows=True]`, whose C function keeps no pointer into
 *        its arguments once it returns. The scoped-pool escape walk reads it;
 *        false for a struct, a bodied task or any other `@extern`.
 */
bool velo_lang_meta_is_borrowing_extern(const velo_ast_node_t *decl);

/**
 * @brief Whether @p decl is a body-less task carrying
 *        `@extern[..., contained=True]`: a World lets its calls run
 *        (docs/testing-dream.md 5.1, DEC-TEST-11 and -36 (a)).
 */
bool velo_lang_meta_is_contained_extern(const velo_ast_node_t *decl);

/**
 * @brief The `runtime=` dispatch class of an `@extern` declaration.
 *
 * INLINE for anything that is not a body-less extern task (including NULL
 * and a malformed attribute — the callers that need the distinction have
 * already validated the declaration; this is a dispatch read, not a
 * validator).
 */
velo_lang_extern_runtime_t
velo_lang_meta_extern_runtime(const velo_ast_node_t *decl);

#endif /* VELO_LANG_META_H */
