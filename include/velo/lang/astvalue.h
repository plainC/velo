/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file astvalue.h
 * @brief Marshalling between `velo_ast_node_t` and the curated `ast` stdlib
 *        module's values (macro system S1, docs/macros-design.md
 *        DEC-MACRO-4).
 *
 * This is the ONE file that knows both zoos: the internal, 68-kind,
 * weekly-churning `velo_ast_kind_t` (ast.h) and the small, stable,
 * naming-frozen `Expr`/`Stmt` sum types the `ast` module (`src/velo/lang/
 * stdlib/ast.velo`) exposes to user code. Two directions:
 *
 * - REFLECT (@ref velo_astvalue_reflect_expr / @ref
 *   velo_astvalue_reflect_stmt): a `velo_ast_node_t` -> a `velo_lang_value_t`
 *   tagged with one of the `ast` module's struct declarations. A node kind
 *   outside the curated roster (or a curated kind used in an uncurated
 *   shape -- a keyword-argument call, a keyword-argument bracket (the plain
 * multi-argument bracket is curated as `MultiIndex`), a multi-target `for`)
 * reflects as `Opaque` rather than failing.
 * - REIFY (@ref velo_astvalue_reify_expr / @ref velo_astvalue_reify_stmt): a
 *   value of the `ast` module's types -> a freshly allocated
 *   `velo_ast_node_t*`, minted the way `typecheck.c`'s `derive_node` mints
 *   synthesized nodes (`calloc` + `aux = -1`, anchored at a caller-supplied
 *   position). An `Opaque` value reifies to a faithful CLONE of the
 *   original node it was reflected from (its own position preserved, not
 *   the anchor's) -- it is carried, never fabricated.
 *
 * NOT wired to any `@quote`/`@splice`/`@macro` surface yet -- that is S2/S3.
 * S1 delivers this marshaller as standalone infrastructure, exercised today
 * only by its own round-trip unit test
 * (`tests/unit/test_lang_astvalue.c`).
 *
 * `Call.args`/`ListLit.elements`/every statement block are plain
 * `List[Expr]`/`List[Stmt]` (docs/json-lowering-design.md
 * DEC-JL-5(c)): earlier revisions of this module used a hand-rolled
 * `ExprList`/`StmtList` Nil/Cons chain instead, because a struct that is
 * itself a member of a sum could not hold `List[<that sum>]` and lower
 * natively (JL-S1/S3 fixed the emitter; this marshaller followed). This
 * marshaller's `reflect_expr_list`/`reify_expr_list` (and their `_stmt_`
 * twins) build/walk an ordinary `velo_lang_list` now, the same shape
 * `reflect_type`/`reify_type` already used for `Type.args: List[Type]`.
 *
 * `Type` also carries `extents: List[Expr]` (docs/
 * tensor-macro-design.md DEC-TM-6), additive and defaulted to `[]`: a
 * bracketed SHAPE list (`Tensor[F32, [2, 3]]`'s `[2, 3]`) reflects its
 * elements as ordinary `Expr` values (an `Int`, a dimension-variable
 * `Ident`, ...) rather than as more `Type`s, and `reify_type` re-wraps a
 * non-empty `extents` in a freshly minted `VELO_AST_LIST` node so the
 * round trip is exact. A bare, unbracketed extent (`Array[F32, 8]`) is
 * a different surface the checker refuses to spell as a shape list, so it
 * is left in `args` exactly as before this field existed — see
 * `reflect_type`/`reify_type`'s own comments in astvalue_reflect.c /
 * astvalue_reify.c.
 */
#ifndef VELO_LANG_ASTVALUE_H
#define VELO_LANG_ASTVALUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/struct.h" /* velo_lang_struct_layouts_t (the decls' layouts) */
#include "velo/lang/type.h" /* velo_lang_type_kind_t */
#include "velo/lang/value.h"

struct velo_lang_list_pool;
struct velo_lang_string_pool;

/** Every curated `ast` module struct this marshaller knows about, in no
 *  particular order beyond "stable enough to index an array with". Adding a
 *  curated kind is adding a row here, in the name table in astvalue.c, and
 *  in ast.velo -- three places, one commit, per DEC-MACRO-4's additive
 *  stability contract. */
typedef enum velo_astvalue_kind {
    VELO_ASTVAL_TYPE = 0,
    VELO_ASTVAL_IDENT,
    VELO_ASTVAL_INT,
    VELO_ASTVAL_FLOAT,
    VELO_ASTVAL_STR,
    VELO_ASTVAL_BOOL,
    VELO_ASTVAL_NONELIT,
    VELO_ASTVAL_BINARY,
    VELO_ASTVAL_UNARY,
    VELO_ASTVAL_CALL,
    VELO_ASTVAL_ATTR,
    VELO_ASTVAL_INDEX,
    VELO_ASTVAL_MULTIINDEX,
    VELO_ASTVAL_PROPAGATE,
    VELO_ASTVAL_LISTLIT,
    VELO_ASTVAL_TUPLELIT,
    VELO_ASTVAL_OPAQUE,
    VELO_ASTVAL_LET,
    VELO_ASTVAL_ASSIGN,
    VELO_ASTVAL_EXPRSTMT,
    VELO_ASTVAL_RETURN,
    VELO_ASTVAL_FAIL,
    VELO_ASTVAL_IF,
    VELO_ASTVAL_WHILE,
    VELO_ASTVAL_FOR,
    VELO_ASTVAL_BLOCK,
    VELO_ASTVAL_PASS,
    /* Item-macro (macro system S4, docs/macros-design.md DEC-MACRO-6;
     * widened per docs/tensor-macro-design.md DEC-TM-7)
     * curated shapes. Field/StructDecl remain INPUT-only (reflected, never
     * reified) -- a struct-decorating macro's own decorated declaration.
     * Param and TaskDecl are used in BOTH directions: reified when an item
     * macro's OUTPUT (`List[TaskDecl]`, each with its own `List[Param]`) is
     * turned into real declarations (S4, struct-decorating; unchanged), and
     * -- new in TM-S3 -- reflected when the DECORATED declaration is itself
     * a task (a task-decorating macro's INPUT). See astvalue_reflect.c's
     * reflect/ reify sections and ast.velo's own doc comments for the full
     * story. A macro's `Param`/`Field`/`TaskDecl` LIST is a plain
     * `List[Param]`/ `List[Field]`/`List[TaskDecl]` -- ordinary
     * `velo_lang_list` build/walk, no dedicated Nil/Cons kind needed. */
    VELO_ASTVAL_PARAM,
    VELO_ASTVAL_FIELD,
    VELO_ASTVAL_STRUCTDECL,
    VELO_ASTVAL_TASKDECL,
    /* small statement/expression shapes, keyword-argument
     * calls, and a decorated task's own `@` attributes --
     * see ast.velo's own doc on each struct for the full reflect/reify
     * story. KWARG/META are plain (non-sum) structs, the same posture
     * PARAM/FIELD already have; the rest are ordinary Expr/Stmt variants. */
    VELO_ASTVAL_CHAR,
    VELO_ASTVAL_BYTES,
    VELO_ASTVAL_DURATION,
    VELO_ASTVAL_COND,
    VELO_ASTVAL_SETLIT,
    VELO_ASTVAL_DICTLIT,
    VELO_ASTVAL_SLICE,
    VELO_ASTVAL_KWARG,
    VELO_ASTVAL_BREAK,
    VELO_ASTVAL_CONTINUE,
    VELO_ASTVAL_SLEEP,
    VELO_ASTVAL_DEFER,
    VELO_ASTVAL_META,
    /* Macro hardening MHF-S1 (docs/macro-hardening-design.md DEC-MHF-5): the
     * error struct a fallible `@macro` (`-> Expr ! MacroError`, etc.) fails
     * with. Never reflected or reified through reflect_expr/reflect_stmt/
     * reify_expr/reify_stmt's switches (it is neither an Expr nor a Stmt
     * variant) — its only consumer is velo_astvalue_macro_error_msg below,
     * which the checker calls on a procedural macro's raw run RESULT before
     * that result is ever handed to reify. */
    VELO_ASTVAL_MACRO_ERROR,
    /* a source position (`path`/`line`/`col`) -- every curated
     * Expr/Stmt member's own trailing `pos: List[SourcePos]` field holds
     * zero or one of these. Named `SourcePos`, not the shorter `Pos` the
     * original slice shipped with: refinement type names share one FLAT
     * namespace with struct names program-wide (typecheck.c's
     * VELO_TC_ANY_MODULE check), and `Pos` collides with `type Pos = int
     * where self > 0`, the language's own flagship refinement example
     * (docs/lang/README.md) -- any program importing `ast` (directly, or
     * through a stdlib module that does) could not write it. Never
     * reflected/reified through reflect_expr/reflect_stmt/reify_expr/
     * reify_stmt's own switches (it is neither an Expr nor a Stmt variant
     * itself) -- see astval_reflect_pos/reify_apply_pos in astvalue_reflect.c /
     * astvalue_reify.c, the only two functions that build or read one. */
    VELO_ASTVAL_SOURCEPOS,
    /* `with Domain(...) as d:` and `match` (with its arms and
     * their patterns). `With`/`Match` are `Stmt` variants; `MatchArm` and
     * `Pattern` are plain structs only ever built/read inside the Match
     * arms of reflect_stmt/reify_stmt (Pattern is recursive, like Type). */
    VELO_ASTVAL_WITH,
    VELO_ASTVAL_MATCH,
    VELO_ASTVAL_MATCHARM,
    VELO_ASTVAL_PATTERN,
    VELO_ASTVAL_COUNT
} velo_astvalue_kind_t;

/** The curated `ast` module's struct declarations, resolved once from a
 *  checked program that has imported it. Every entry is a BORROWED pointer
 *  into that program's AST -- the program must outlive any value this
 *  marshaller builds against these decls, and any node reified through
 *  them. Enum members (`BinOp`/`UnOp`/`AssignOp`) need no decl: an enum
 *  value is a bare `int` at runtime (no `VELO_LANG_ENUM` kind exists), so
 *  they round-trip as plain ordinals -- see astvalue.c's token maps. */
typedef struct velo_astvalue_decls {
    const velo_ast_node_t *decl[VELO_ASTVAL_COUNT];
    /** The layout every `ast` struct this marshaller mints is stamped with:
     * one TYPED layout per curated decl, interned by
     *  velo_astvalue_decls_collect from each field's ANNOTATION (a closed
     *  vocabulary, docs/vm-debox-design.md DEC-635-1) and NEVER from its
     *  FIELD rtypes -- under `--ast-roundtrip` those are already freed
     *  and an unchecked load never recorded them. The
     *  kinds are the checker's (velo_astvalue_decls_kinds_agree pins it).
     *  Owned: release with velo_astvalue_decls_fini once every value built
     *  against them is gone. */
    velo_lang_struct_layouts_t layouts;
    const velo_lang_struct_layout_t *layout[VELO_ASTVAL_COUNT];
} velo_astvalue_decls_t;

/** @brief Release the layouts @p decls owns. NULL-safe; the decl pointers
 *         were always borrowed. */
void velo_astvalue_decls_fini(velo_astvalue_decls_t *decls);

/**
 * @brief Resolve every curated struct decl by name from `program`'s
 *        top-level items (the `ast` module must already be imported into
 *        it, e.g. `from ast import *`), scoped to the `ast` module when the
 *        program's module ids name it (velo_astvalue_ast_module), so a user
 *        declaration of the same name is never taken for a curated one.
 *
 * Loud, not silent, on a shape mismatch: returns false (having logged which
 * name(s) it could not find as a struct declaration) rather than leaving a
 * NULL entry for reflect/reify to dereference later. astvalue.c and
 * ast.velo ship in the same commit, so this should never fail against a
 * program that actually imported `ast` -- if it does, the two have drifted.
 */
bool velo_astvalue_decls_collect(const velo_ast_node_t *program,
                                 velo_astvalue_decls_t *out);

/**
 * @brief The `ast` module's id in @p program, into @p *mod_id: the module
 *        that declares EVERY curated struct name (a user module that shadows
 *        one, a `struct Ident` of its own, is not it). False when no module
 *        does -- an unloaded program, or one whose ids were zeroed (the
 *        macro sub-program). velo_astvalue_decls_collect scopes its search
 *        to it.
 */
bool velo_astvalue_ast_module(const velo_ast_node_t *program, uint16_t *mod_id);

/**
 * @brief velo_astvalue_decls_collect over the @p ncands declarations
 *        @p cands only -- the caller's record of which declarations came
 *        from the `ast` module, for a program whose module ids do not say
 *        it (the macro sub-program's clones zero them; typecheck_macro.c
 *        records the clones of the `ast` module's own declarations while
 *        cloning). Among same-named candidates the last one wins.
 */
bool velo_astvalue_decls_collect_from(const velo_ast_node_t *const *cands,
                                      size_t ncands,
                                      velo_astvalue_decls_t *out);

/**
 * @brief Whether every curated layout of @p decls has the same field kinds
 *        as the TYPED layout @p typed holds for the same decl (the
 *        compiler's, interned from the live FIELD rtypes:
 *        velo_lang_struct_layouts_intern) -- the pin that the annotation rule
 *        velo_astvalue_decls_collect lays the `ast` structs out by agrees
 *        with the checker's rule. A decl @p typed
 *        holds no layout for counts as disagreeing. Logs the first
 *        disagreement. The macro layer checks it in every build where the
 *        sub-program's compiled layouts exist (typecheck_macro.c), failing
 *        the expansion rather than running a disagreeing bridge.
 */
bool velo_astvalue_decls_kinds_agree(const velo_astvalue_decls_t *decls,
                                     const velo_lang_struct_layouts_t *typed);

/**
 * @brief An `Opaque` value's registry: borrowed `velo_ast_node_t*` pointers
 *        for nodes outside the curated surface, indexed by handle.
 *
 * Does not own the nodes -- the caller's AST does; @ref
 * velo_astvalue_ctx_fini frees only the registry's own array. Scoped to one
 * reflect/reify "session" (a single call tree of reflect calls, followed by
 * the reify calls that consume their Opaque handles) -- S1 has only short-
 * lived user surface yet; S2/S3 own that lifetime once one exists.
 */
typedef struct velo_astvalue_ctx {
    const velo_ast_node_t **opaque_nodes; /**< Borrowed. */
    size_t opaque_count;
    size_t opaque_cap;
    /** Current reify recursion depth (macro system S3's reify-side safety
     *  bound, added on review): reify_expr/reify_stmt (astvalue_reify.c)
     * increment this on entry and decrement on every exit, refusing (returning
     * NULL) past VELO_ASTVALUE_REIFY_MAX_DEPTH rather than growing the C stack
     *  without bound. A macro's FUEL budget (~1M VM steps) does not bound
     *  this: fuel bounds how much WORK a macro's own code does building a
     *  value, not how DEEP the value it builds is, and a left-leaning
     *  `Binary` chain built one loop iteration at a time reaches a depth far
     *  past what an 8 MB C stack survives long before fuel would ever stop
     *  it (measured: depth 60 000 segfaults reify, in-budget at ~60 000
     *  steps). Reflect has no matching field: it walks an EXISTING
     *  `velo_ast_node_t` tree, which the parser/checker already bound in
     *  size long before a macro could see it. */
    size_t reify_depth;
    /** Optional per-kind Opaque-reflection observer. When
     *  non-NULL, called once for every node reflect_expr/reflect_stmt falls
     *  back to `Opaque` for, naming the ORIGINAL node's own
     *  `velo_ast_kind_t` -- never consulted by reflect/reify's own
     *  correctness, purely a hook for `tools/ast_census.sh` (ast_roundtrip.h)
     *  to tally "how much of the corpus still falls outside the curated
     *  surface" without re-deriving reflect's own dispatch logic. Wired at
     *  the single chokepoint every Opaque registration already goes through
     *  (`astval_opaque_register`), so it sees every occurrence exactly once.
     * Left NULL by @ref velo_astvalue_ctx_init, the default of "keep no
     *  census". */
    void (*opaque_census)(void *user, velo_ast_kind_t kind);
    /** Passed as `user` to @ref opaque_census; meaningless without it. */
    void *opaque_census_user;
    /** Set by a reify function on a SPECIFIC, nameable refusal it can name
     *  precisely (docs/tensor-macro-design.md DEC-TM-9) --
     *  e.g. a `Param` with `has_default = True` (no default VALUE was ever
     *  captured to reify an initializer from) or `is_vararg = True` (no way
     *  to tell `*args` from `**kwargs`), or a `TaskDecl.doc` that is not
     *  `"""`-quoted. Empty (`reify_err[0] == '\0'`, the state
     *  @ref velo_astvalue_ctx_init leaves it in) when reify instead failed
     *  for a reason with nothing more specific to say (OOM, a malformed
     *  value from a struct of the wrong kind) -- the caller's existing
     *  generic "could not be reified" message covers that case. SET-ONCE:
     *  every reify function checks `reify_err[0] == '\0'` before writing, so
     *  the FIRST (deepest, since reify bails immediately on any failure)
     *  refusal wins and a later, less specific failure on the way back up
     *  the call stack never overwrites it. Borrowed by nothing -- a fixed
     *  buffer, copied out by the caller (typecheck.c's item-macro synthesis
     *  band) before this ctx is torn down. */
    char reify_err[192];
    /** The bytes this ctx's reify has minted: a node per Expr/Stmt it
     *  reifies, the text it copies and each Opaque subtree it clones. A
     *  value may share a node many times over, and each use reifies anew, so
     *  the output can be exponential in the value; past @c reify_limit
     *  (0: none, the default) reify refuses through @c reify_err, and
     *  every reify call after a refusal returns at once. */
    size_t reify_bytes;
    /** See @c reify_bytes; the caller sets it (the macro memory budget).
     *  A ctx whose reify recorded a refusal (@c reify_err) refuses every
     *  later reify through it. */
    size_t reify_limit;
    /** The PROGRAM a reflected node's own `mod_id` resolves against,
     *  via its `mod_paths`/`nmod_paths` (ast.h) -- what
     *  @ref astval_reflect_pos (astvalue_reflect.c) reads to turn a node's
     * effective `mod_id` (see @ref cur_mod below) into the `SourcePos.path`
     * string a macro author sees, the reverse of what
     * `velo_astvalue_reify_expr`/
     *  `_stmt`'s own `owner_program` PARAMETER resolves a `SourcePos.path`
     *  back into on the way out. Two separate plumbing paths for the same
     *  table because reflect has no `owner_program` parameter of its own to
     *  repurpose -- adding one would touch every reflect_* signature in this
     *  file, where this field touches only @ref velo_astvalue_ctx_init and
     *  the handful of callers that already have a program in scope.
     *  Borrowed; left NULL by @ref velo_astvalue_ctx_init (every reflected
     *  position then carries an empty `path`, exactly as if every node were
     *  in the main module) -- set it explicitly only when a reflected
     *  node's module might actually differ from module 0, i.e. once a
     *  program has gone through the loader. */
    const velo_ast_node_t *owner_program;
    /** The module a REFLECT caller is currently processing,
     *  used by @ref astval_reflect_pos as the FALLBACK `mod_id` for a node
     * whose own is 0 -- which is every ordinary statement/expression node, not
     *  only an unset one: the loader stamps `mod_id` on DECLARATIONS alone
     *  (ast.h's own doc on the field), so a `LET`/`BINARY`/... reached while
     *  reflecting a task's body is NEVER individually stamped and reads as
     *  module 0 regardless of which module actually wrote it. Set this to
     *  the DECORATED declaration's own `mod_id` (itself a real, stamped
     *  value) before reflecting it, so a node's resolved `SourcePos.path`
     *  names the file the macro's target actually lives in rather than
     *  defaulting to the main module's. Left 0 by @ref
     *  velo_astvalue_ctx_init, which is harmless when `owner_program` is
     *  also unset (0 still means "main", the same default `owner_program`
     *  NULL already produces) and correct for a single-file program (every
     *  node is module 0 regardless). */
    uint16_t cur_mod;
    /** Expression levels the reflect walk is inside right now:
     *  past a fixed bound (150 levels) it stops marshalling and keeps the
     *  rest of the tree as one Opaque handle, so a deep tree (a long chain,
     *  or stacked ones) cannot overflow the C stack. */
    int reflect_depth;
} velo_astvalue_ctx_t;

/** @brief Zero-initialise a registry. */
void velo_astvalue_ctx_init(velo_astvalue_ctx_t *ctx);

/** @brief Free a registry's own array (never the borrowed nodes it points
 *         to). NULL-safe. */
void velo_astvalue_ctx_fini(velo_astvalue_ctx_t *ctx);

/**
 * @brief Reflect an expression-position node into a value of the `ast`
 *        module's `Expr` sum.
 *
 * A node kind outside the curated roster, or a curated kind used in an
 * uncurated shape (a call with a keyword argument, a multi-argument
 * subscript), reflects as `Opaque` rather than failing. Returns false only
 * on allocation failure (an `Opaque` handle registration or a pooled value
 * construction running out of memory); `node` itself is never modified.
 */
bool velo_astvalue_reflect_expr(velo_astvalue_ctx_t *ctx,
                                const velo_astvalue_decls_t *decls,
                                struct velo_lang_struct_pool *spool,
                                struct velo_lang_list_pool *lpool,
                                struct velo_lang_string_pool *strpool,
                                const velo_ast_node_t *node,
                                velo_lang_cell_t *out);

/**
 * @brief Reflect @p n expression-position nodes into one `List[Expr]` value.
 *
 * The `*rest: Expr` VARIADIC macro parameter's slot: a macro's
 * surplus positional arguments are collected by @ref velo_ast_bind_call into
 * a plain C array, which has no @c velo_ast_list_t to hand the per-node
 * reflector. Same element contract and same failure contract as @ref
 * velo_astvalue_reflect_expr (false only on allocation failure); @p n may be
 * 0, which reflects as the empty list.
 */
bool velo_astvalue_reflect_expr_list(velo_astvalue_ctx_t *ctx,
                                     const velo_astvalue_decls_t *decls,
                                     struct velo_lang_struct_pool *spool,
                                     struct velo_lang_list_pool *lpool,
                                     struct velo_lang_string_pool *strpool,
                                     const velo_ast_node_t *const *items,
                                     size_t n, velo_lang_cell_t *out);

/**
 * @brief Reflect a statement-position node into a value of the `ast`
 *        module's `Stmt` sum. Same contract as @ref
 *        velo_astvalue_reflect_expr.
 */
bool velo_astvalue_reflect_stmt(velo_astvalue_ctx_t *ctx,
                                const velo_astvalue_decls_t *decls,
                                struct velo_lang_struct_pool *spool,
                                struct velo_lang_list_pool *lpool,
                                struct velo_lang_string_pool *strpool,
                                const velo_ast_node_t *node,
                                velo_lang_cell_t *out);

/**
 * @brief Reify a value of the `ast` module's `Expr` sum into a freshly
 *        allocated `velo_ast_node_t*`.
 *
 * Every synthesized node (every curated kind) is minted the way
 * `typecheck.c`'s `derive_node` mints synthesized nodes: `calloc`,
 * `aux = -1`, `line`/`col`/`mod_id` copied from `at` -- so an error inside a
 * reified tree points at the call site, not at line 1 (the DEC-6 "v1-cheap"
 * posture: nested children share `at`'s position too, not any position of
 * their own, since none exists for a value that did not come from source).
 * An `Opaque` value is the one exception: it reifies to a CLONE of the
 * original node it was reflected from (via `ctx`), preserving that node's
 * OWN line/col/mod_id rather than `at`'s, and its text interned onto
 * `owner_program` -- it is carried losslessly, never fabricated.
 *
 * @param owner_program The PROGRAM node string literals intern onto via
 *        `velo_ast_own_text` (need not be `at`'s own program, but must
 *        outlive the reified tree).
 * @return NULL on a decl mismatch (`value` is not a `velo_lang_struct`
 *         tagged with one of `decls`' entries), an unresolvable `Opaque`
 *         handle (out of `ctx`'s range, or from a different `ctx`), or
 *         allocation failure.
 */
velo_ast_node_t *velo_astvalue_reify_expr(velo_astvalue_ctx_t *ctx,
                                          const velo_astvalue_decls_t *decls,
                                          velo_ast_node_t *owner_program,
                                          velo_lang_cell_t value,
                                          const velo_ast_node_t *at);

/**
 * @brief Reify a value of the `ast` module's `Stmt` sum into a freshly
 *        allocated `velo_ast_node_t*`. Same contract as @ref
 *        velo_astvalue_reify_expr.
 */
velo_ast_node_t *velo_astvalue_reify_stmt(velo_astvalue_ctx_t *ctx,
                                          const velo_astvalue_decls_t *decls,
                                          velo_ast_node_t *owner_program,
                                          velo_lang_cell_t value,
                                          const velo_ast_node_t *at);

/**
 * @brief Reflect a decorated STRUCT declaration into a value of the `ast`
 *        module's `StructDecl` struct (macro system S4, docs/macros-design.md
 *        DEC-MACRO-6) -- its name and its fields, structurally (never a
 *        resolved type). `node` must be a `VELO_AST_STRUCT_DECL`. Same
 *        failure contract as @ref velo_astvalue_reflect_expr: returns false
 *        only on allocation failure.
 */
bool velo_astvalue_reflect_structdecl(velo_astvalue_ctx_t *ctx,
                                      const velo_astvalue_decls_t *decls,
                                      struct velo_lang_struct_pool *spool,
                                      struct velo_lang_list_pool *lpool,
                                      struct velo_lang_string_pool *strpool,
                                      const velo_ast_node_t *node,
                                      velo_lang_cell_t *out);

/**
 * @brief Reflect a decorated TASK declaration into a value of the `ast`
 *        module's `TaskDecl` struct (docs/tensor-macro-
 *        design.md DEC-TM-7) -- its name, parameters (`List[Param]`, each
 *        carrying `mutable`), optional return type, and body
 *        (`List[Stmt]`), all structurally (never a resolved type -- same
 *        posture as @ref velo_astvalue_reflect_structdecl). `node` must be a
 *        `VELO_AST_TASK_DECL`. Same failure contract as @ref
 *        velo_astvalue_reflect_expr: returns false only on allocation
 *        failure.
 */
bool velo_astvalue_reflect_taskdecl(velo_astvalue_ctx_t *ctx,
                                    const velo_astvalue_decls_t *decls,
                                    struct velo_lang_struct_pool *spool,
                                    struct velo_lang_list_pool *lpool,
                                    struct velo_lang_string_pool *strpool,
                                    const velo_ast_node_t *node,
                                    velo_lang_cell_t *out);

/**
 * @brief Reify a `List[TaskDecl]` value into a sequence of freshly allocated
 *        `VELO_AST_TASK_DECL` nodes, appended to @p out in order (macro
 *        system S4). Same minting/position
 *        contract as @ref velo_astvalue_reify_expr; an already-partially-
 *        filled @p out is left as-is on failure (the caller frees what it
 *        appended). Returns false on a decl-shape mismatch, an unresolvable
 *        `Opaque` inside a reified `Type` (none exist in `Type`'s own
 *        shape, so this cannot occur via `Type` alone, but the depth guard
 *        still applies to a maliciously/accidentally cyclic value), or
 *        allocation failure. @p list is the BARE list (a
 *        macro result's payload by its static kind, velo_lang_macro_run_
 *        result_kind); NULL (None) is refused.
 */
bool velo_astvalue_reify_decl_list(velo_astvalue_ctx_t *ctx,
                                   const velo_astvalue_decls_t *decls,
                                   velo_ast_node_t *owner_program,
                                   const struct velo_lang_list *list,
                                   const velo_ast_node_t *at,
                                   velo_ast_list_t *out);

/** Recommended buffer CAPACITY (bytes, including the trailing "..." and the
 *  NUL) for a caller's local array passed to @ref
 *  velo_astvalue_macro_error_msg — big enough for a short macro name's
 *  worth of message with room to spare, but NOT by itself a guarantee that
 *  the whole thing fits inside `tc_fail`'s own VELO_LANG_EVAL_ERROR_MAX
 *  (160, value.h): a `tc_fail(tc, ..., "macro '%.*s': %s", ..., buf)`-shaped
 *  format also spends bytes on the macro's own NAME ahead of `buf`, and for
 *  a long enough name this constant alone leaves no room for tc_fail's
 *  vsnprintf to keep the "..." this function wrote (review-caught — a macro
 *  name past roughly 22 characters silently lost its truncation marker
 *  before this was accounted for). A caller building such a format string
 *  should therefore pass a smaller, SITE-COMPUTED `buf_size` — e.g.
 *  `VELO_LANG_EVAL_ERROR_MAX - 1 - <this site's own fixed prefix bytes> -
 *  <name length>`, floored at 5 and capped at this constant (typecheck.c's
 *  `macro_error_msg_budget` is the one copy) — while still sizing the local
 *  array itself at this constant, since `buf_size` only ever narrows what
 *  gets used, never what must be allocated. */
#define VELO_ASTVALUE_MACRO_ERROR_MSG_MAX 128

/**
 * @brief True iff @p value is a `MacroError` struct value (macro hardening
 *        MHF-S1, docs/macro-hardening-design.md DEC-MHF-5) — the failure
 *        channel a fallible procedural macro's `-> ... ! MacroError` return
 *        uses.
 *
 * On a match, copies the error's `msg` field into @p buf (NUL-terminated, at
 * most @p buf_size - 1 bytes of content), truncating with a trailing "..."
 * when the message does not fit whole — a VISIBLE truncation, never a
 * silent one. @p buf_size must be at least 5 (room for one content byte,
 * "...", and the NUL) — a smaller value is refused gracefully (@p buf comes
 * back as an empty string) rather than underflowing; see @ref
 * VELO_ASTVALUE_MACRO_ERROR_MSG_MAX's own doc for why a caller may need to
 * pass less than that constant even though its array is sized to it.
 *
 * MUST be called, and @p buf's content consumed (e.g. copied into a
 * diagnostic), BEFORE the sub-VM run that produced @p value is freed (@ref
 * velo_lang_macro_run_free / `velo_lang_macro_run_t`'s destructor): `msg` is
 * a `str` value living in that run's own arena, and reading it after
 * teardown is a use-after-free. This function exists precisely so a caller
 * can satisfy the read-before-free contract (vm.h) for a MacroError result
 * the same way it already does for an ordinary `velo_lang_eval_diag_t`.
 *
 * @p kind is @p value's STATIC kind (the run's result kind,
 * velo_lang_macro_run_result_kind): only an ERROR UNION (`-> ... !
 * MacroError`) can hold a MacroError, so any other kind is false with no
 * read, and an error union's discriminant is its cell's tag -- the one
 * genuine cell read of a macro result.
 *
 * @return false if @p value is not a MacroError struct (@p buf is left
 *         untouched); true otherwise (@p buf holds the copied — possibly
 *         truncated, possibly empty — message).
 */
bool velo_astvalue_macro_error_msg(const velo_astvalue_decls_t *decls,
                                   velo_lang_cell_t value,
                                   velo_lang_type_kind_t kind, char *buf,
                                   size_t buf_size);

/**
 * @brief When @p value is a `MacroError` carrying a position (its `pos`
 *        field holds one `SourcePos` with a line above 0), overwrite the
 *        `line`/`col`/`mod_id` of @p at with it and return true; otherwise
 *        return false with @p at untouched.
 *
 * The position is read exactly as reify reads a curated node's own `pos`
 * (`path` resolved against the module paths of @p owner_program, `""` the
 * main file). @p kind is the static kind of @p value, as for @ref
 * velo_astvalue_macro_error_msg, and the same read-before-free contract
 * holds: call it before the sub-VM run that produced @p value is freed.
 */
bool velo_astvalue_macro_error_pos(const velo_astvalue_decls_t *decls,
                                   const velo_ast_node_t *owner_program,
                                   velo_lang_cell_t value,
                                   velo_lang_type_kind_t kind,
                                   velo_ast_node_t *at);

/* ---------------------------------------------------------------------- *
 * THE ASTVALUE BRIDGE (docs/export-structured-design.md §4):
 * a `velo_ast_node_t` <-> the C MIRROR of the curated value, as an `@export`
 * library (`velo --emit-lib`) spells it in its generated header — so the C
 * compiler can hand a velo-written pass a `TaskDecl`/`Expr`/`Stmt` and take
 * one back with no pass-specific C. Each wrapper is reflect (above) + the
 * generic shape-table converter (velo/lang/exportvalue.h), or that converter
 * + reify (above): this file stays the ONE copy of node-shape knowledge, the
 * converter knows kinds and offsets only, and the mirror comes out of — or
 * goes into — the library's own tables (`<stem>_shape_<Type>` /
 * `<stem>_sum_<X>`, cgexport.h), never a second marshaller. The VM value in
 * the middle is a per-call scratch the wrapper owns and frees. Implemented
 * in exportvalue.c (astvalue.c is untouched by design).
 *
 * A refusal of the CONVERSION (a mirror that does not fit its shape, an
 * unknown sum tag, a malformed string or list — exportvalue.h names them)
 * is reported through @ref velo_astvalue_ctx_t::reify_err, this ctx's one
 * diagnostic channel, in BOTH directions and under the same set-once rule;
 * the message opens `bridge:`. `Opaque.handle` crosses as the `int` it is:
 * the registry stays in @p ctx, so reify through the SAME ctx
 * that reflected is what makes an Opaque come back as its clone.
 * ---------------------------------------------------------------------- */

struct velo_export_arena;
struct velo_export_shape;
struct velo_export_sum;

/**
 * @brief Reflect @p node (expression position) into the sum mirror at @p out
 *        — `sum->size` bytes the caller owns, a `struct <stem>_<Expr>` — with
 *        its payload deep-copied into @p arena (cgexport.h rule 2: valid until
 *        the arena is reset or destroyed). Same Opaque posture and failure
 *        contract as @ref velo_astvalue_reflect_expr, plus the conversion
 *        refusals above (false, `reify_err` set).
 */
bool velo_astexport_reflect_expr(velo_astvalue_ctx_t *ctx,
                                 const velo_astvalue_decls_t *decls,
                                 const velo_ast_node_t *node,
                                 struct velo_export_arena *arena,
                                 const struct velo_export_sum *sum, void *out);

/** @brief The statement-position twin of @ref velo_astexport_reflect_expr. */
bool velo_astexport_reflect_stmt(velo_astvalue_ctx_t *ctx,
                                 const velo_astvalue_decls_t *decls,
                                 const velo_ast_node_t *node,
                                 struct velo_export_arena *arena,
                                 const struct velo_export_sum *sum, void *out);

/**
 * @brief Reflect the TASK_DECL @p node into a `TaskDecl` mirror allocated in
 *        @p arena (a `struct <stem>_<TaskDecl> *`, written to @p out; NULL on
 *        failure). Same contract as @ref velo_astvalue_reflect_taskdecl plus
 *        the conversion refusals.
 */
bool velo_astexport_reflect_taskdecl(velo_astvalue_ctx_t *ctx,
                                     const velo_astvalue_decls_t *decls,
                                     const velo_ast_node_t *node,
                                     struct velo_export_arena *arena,
                                     const struct velo_export_shape *shape,
                                     void **out);

/**
 * @brief Reify the Expr sum mirror at @p mirror (a `struct <stem>_<Expr>`)
 *        into a freshly allocated node — @ref velo_astvalue_reify_expr's
 *        contract (minting, `at`, `owner_program`, the Opaque clone through
 *        the same @p ctx). NULL on a conversion refusal or a reify refusal
 *        (`reify_err`), and for a None mirror (tag 0 / NULL payload), which
 *        names no node.
 */
velo_ast_node_t *velo_astexport_reify_expr(velo_astvalue_ctx_t *ctx,
                                           const velo_astvalue_decls_t *decls,
                                           velo_ast_node_t *owner_program,
                                           const struct velo_export_sum *sum,
                                           const void *mirror,
                                           const velo_ast_node_t *at);

/** @brief The statement twin of @ref velo_astexport_reify_expr. */
velo_ast_node_t *velo_astexport_reify_stmt(velo_astvalue_ctx_t *ctx,
                                           const velo_astvalue_decls_t *decls,
                                           velo_ast_node_t *owner_program,
                                           const struct velo_export_sum *sum,
                                           const void *mirror,
                                           const velo_ast_node_t *at);

/**
 * @brief Reify the `TaskDecl` mirror at @p mirror (a `struct
 *        <stem>_<TaskDecl> *`; NULL is None and yields NULL) into one freshly
 *        allocated `VELO_AST_TASK_DECL` — through @ref
 *        velo_astvalue_reify_decl_list over a singleton list, so its contract
 *        (and its `has_default`/`is_vararg` refusals) is this one's.
 */
velo_ast_node_t *velo_astexport_reify_taskdecl(
    velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
    velo_ast_node_t *owner_program, const struct velo_export_shape *shape,
    const void *mirror, const velo_ast_node_t *at);

#endif /* VELO_LANG_ASTVALUE_H */
