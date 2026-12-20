/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file meta.c
 * @brief The `@` meta layer — compile-time attributes (see meta.h).
 *
 * @c g_attrs is the one table that says what `@` attributes exist: each one's
 * FORM (a decorator `@name[args]`, which parameterises the declaration below
 * it; or an action `@name(args)`, which decorates nothing and fires where it is
 * written), the arguments it takes, and what it may decorate.
 *
 * The ACTIONS run in one pass of their own (velo_lang_meta_actions), over the
 * program's `actions` list, BEFORE the type check — an action fires as the
 * compiler reads it, so `@compile_error` reports itself rather than the type
 * errors of the stub it guards.
 *
 * The DECORATORS run in two passes over the CHECKED program. The first
 * validates every attribute and collects the declarations they affect; the
 * second walks the bodies and applies them — today: a call to a `@deprecated`
 * task raises a warning.
 *
 * A use inside DEPRECATED CODE does not warn — neither from a `@deprecated`
 * task, nor from a task of a `@deprecated` module. That is the C/C++ rule, and
 * it is what makes a phased removal workable: code on its way out may call its
 * deprecated peers while it still exists, without burying the caller who has
 * NOT migrated in warnings from the very code that is being removed.
 */

#include "velo/lang/meta.h"

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"
#include "velo/lang/mangle.h"
#include "velo/lang/meta_internal.h"
#include "velo/lang/native.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/types.h"

/* Which of the two `@` forms an attribute is. The bracket the author wrote says
 * which one they MEANT (the parser records it on the node's `flag`), and the
 * table says which one the attribute IS — so a mismatch is a clean error naming
 * the form to use, not a silent misreading. */
typedef enum {
    META_DECORATOR, /* `@name` / `@name[args]` — parameterises what follows */
    META_ACTION,    /* `@name(args)` — the compiler invokes it where written */
} meta_form_t;

/* Where an attribute may be WRITTEN. An attribute is legal in exactly the
 * positions its row names, which is what lets each misplacement say where the
 * thing actually belongs rather than merely that it cannot go here. */
typedef enum {
    META_POS_MODULE = 1u << 0, /* a decorator, above the module docstring */
    META_POS_TASK = 1u << 1,   /* a decorator, above a task */
    META_POS_TOPLEVEL =
        1u << 2,               /* an action, standing among the declarations */
    META_POS_EXPR = 1u << 3,   /* an invocation, inside an expression/a type */
    META_POS_STRUCT = 1u << 4, /* a decorator, above a struct */
    META_POS_ENUM = 1u << 5,   /* a decorator, above an enum (@derive[name]) */
    META_POS_SUM = 1u << 6,    /* a decorator, above `type S = A | B` */
    META_POS_METHOD = 1u << 7, /* a decorator, above a struct's method */
} meta_pos_t;

/* One known `@` attribute: its name, its form, where it may be written, and the
 * arguments it takes. The single source of truth for the `@` surface — a new
 * attribute is a row here plus its effect: in apply_metas / the use-site walk
 * (a decorator), in fire_action (a top-level action), or in the type checker (a
 * compile-time EXPRESSION, whose meaning needs the type environment — see the
 * seam note on velo_lang_meta_expr in meta.h).
 *
 * ~10 padding bytes per row, deliberately: the field order IS the row order
 * the hand-written table below is read and edited in, and the table is a
 * handful of static rows — reordering to reclaim bytes would trade its
 * readability for nothing. */
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct {
    const char *name;
    meta_form_t form;
    unsigned positions; /* a set of meta_pos_t */
    int min_args;       /* POSITIONAL arguments */
    int max_args;       /* … */
    bool string_args;   /* every argument must be a string literal */
    /* The severity a DIAGNOSTIC action reports at — read by fire_action for
     * the fired-where-read actions. Unread by any other form: a decorator's
     * effect raises its own diagnostic (see warn_uses), and a compile-time
     * expression raises none. */
    velo_lang_severity_t severity;
    /* A CHECKED action: its meaning needs the TYPE ENVIRONMENT, so the type
     * checker's own pass evaluates it — fire_action validates it and passes
     * over it, and the loader's merge carries it into the merged program
     * (a fired-where-read diagnostic is not carried: it would fire twice). */
    bool checked;
    /* A keyword-taking attribute's allowed STRING-valued key names,
     * NULL-terminated. NULL = the attribute takes no keyword argument (every
     * kwarg is rejected — the default). `@extern` is the first and only user;
     * whose keys are REQUIRED (and what they mean) is per-position and lives in
     * velo_lang_meta_extern, not the table. */
    const char *const *keys;
    /* Allowed BOOLEAN-valued key names (value must be a `true`/`false`
     * literal), NULL-terminated; NULL = none. Separate from @c keys so the
     * surface pass enforces the right literal kind per key. */
    const char *const *bool_keys;
    /* Allowed INTEGER-valued key names (value must be an integer literal),
     * NULL-terminated; NULL = none. The language's first int-valued
     * attribute kwarg is `@extern[ticks=...]` — the third
     * literal kind the shared surface validator tells apart. */
    const char *const *int_keys;
    /* Allowed NAME-valued key names (value a bare name or a list of bare
     * names), NULL-terminated; NULL = none. Which names a key takes is the
     * meaning pass's (`@facts`' uses= in velo_lang_meta_facts). */
    const char *const *name_keys;
    /* Allowed DURATION-valued key names (value a duration literal, `200ms`),
     * NULL-terminated; NULL = none. */
    const char *const *duration_keys;
} meta_attr_t;

/* `@extern`'s STRING keys: the C header to `#include`, the C symbol/type name
 * (which may differ from the velo name), the shared library the VM dlopens
 * (blocking function), and the registered module a coroutine task lives in. */
static const char *const extern_keys[] = {"header",    "name",      "lib",
                                          "module",    "runtime",   "free",
                                          "emit_cast", "array_len", NULL};
/* `@extern`'s BOOLEAN keys: coroutine=True marks a spawn-service module task
 * (bound to a registered module, not a dlsym'd C symbol); contained=True lets
 * a World run the C function (velo/world.h). */
static const char *const extern_bool_keys[] = {"coroutine", "borrows",
                                               "contained", NULL};
/* `@extern`'s INTEGER keys: ticks=<int> declares a ~constant-time cost
 * bound. What the value may BE (positive; exclusive with
 * runtime=) is the meaning pass's, in velo_lang_meta_extern. */
static const char *const extern_int_keys[] = {"ticks", NULL};

/* `@native`'s keys. `module=` is REQUIRED and names the registry module the
 * row belongs to — it cannot be inferred from the declaration, because the
 * loader keeps modules' DECLARATIONS rather than the modules themselves and
 * both backends re-check from the merged program alone (see CLAUDE.md on the
 * module graph). `name=` is the registry entry and defaults to the
 * declaration's own name; it is not a C symbol, since the C spelling lives in
 * the row's cname so that both backends read one source. */
static const char *const native_keys[] = {"module", "name", NULL};

/* `@abi`'s STRING keys. ONE today — the emitted-C symbol prefix — and the
 * table is a list rather than a bool because `@abi` is deliberately a FAMILY
 * HOME: the other configurability item (naming the generated source and
 * header) rides this same kwarg surface later as `source=` / `header=` instead
 * of spawning a sibling attribute per knob. Adding one then is a string in
 * this array and an arm in velo_lang_meta_abi_prefix's neighbour, not a new
 * decorator the naming freeze has to rule on again. */
static const char *const abi_keys[] = {"prefix", NULL};

/* `@facts`' keys, one per fact a contract can name: a count, two verdicts, a
 * set of capability classes and a set of error types. What each value means is
 * velo_lang_meta_facts'. */
static const char *const facts_bool_keys[] = {"native", "rewinds", NULL};
static const char *const facts_int_keys[] = {"parks", NULL};
static const char *const facts_name_keys[] = {"uses", "fails", NULL};

/* `@test`'s keys: the per-test deadline (velo_lang_meta_test_deadline) and
 * the memory budgets, native and VM (velo_lang_meta_test_memory). */
static const char *const test_duration_keys[] = {"deadline", NULL};
static const char *const test_int_keys[] = {"memory", "memory_vm", NULL};

static const meta_attr_t g_attrs[] = {
    /* `@deprecated` or `@deprecated["why / what to use instead"]`, on a task or
     * on a whole module. */
    {"deprecated", META_DECORATOR, META_POS_MODULE | META_POS_TASK, 0, 1, true,
     VELO_LANG_SEVERITY_WARNING},
    /* `@derive[str, …]` on a struct: the compiler synthesizes the named methods
     * (str/eq/iter). The arguments are bare identifiers naming the targets and
     * `iter`'s walk modifiers — not string literals — so the table only bounds
     * their count; velo_lang_meta_derives checks each name. The cap allows
     * every target plus a fully-spelled walk
     * (`str, eq, iter, graph, bfs, postorder`). */
    {"derive", META_DECORATOR, META_POS_STRUCT | META_POS_ENUM | META_POS_SUM,
     1, 6, false, VELO_LANG_SEVERITY_NOTE},
    /* `@unique` on an enum: no two members may share a value. Argless; the
     * value comparison needs the parsed member values, so the CHECKER owns
     * that half (the usual table split). */
    {"unique", META_DECORATOR, META_POS_ENUM, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@flags` on an enum: a bit-set enum — powers-of-two auto-numbering
     * (the PARSER bakes it, gated on the attribute's presence like
     * `@extern`'s body-less grammar), bitwise ops in the enum type, `in`
     * membership. Argless; the negative-value check is the checker's. */
    {"flags", META_DECORATOR, META_POS_ENUM, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@priority[HIGH]` on a task: the scheduling band its spawned instances
     * are queued in. The argument is a BARE band name — the table bounds only
     * the count; which names exist, and what they mean, is
     * velo_lang_meta_priority's (the `@derive` pattern). The band needs no type
     * environment, so the checker has no half of this one. */
    {"priority", META_DECORATOR, META_POS_TASK, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@positive[a, b]` on a task: the named parameters take a value of at
     * least 1 (a timeout whose 0 or negative the task faults on). A call
     * passing a LITERAL under 1 for one is refused at check time; the names
     * are bare parameter names, validated by the checker
     * (tc_check_positive_decl). */
    {"positive", META_DECORATOR, META_POS_TASK, 1, 8, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@macro` on a task (docs/macros-design.md, macro system DEC-MACRO-2):
     * marks it a MACRO DEFINITION rather than an ordinary task — its `return
     * @quote…` body is a TEMPLATE, never run, and `@name(args)` at an
     * expression or statement position that does not name a KNOWN attribute
     * (this table) falls through to a visible `@macro` task of that name
     * (typecheck.c's macro expander owns the fall-through and everything
     * `@macro` means; this row exists only so the position/form/arity surface
     * — decorator, above a task, no arguments — is validated the same way
     * every other attribute's is).
     *
     * `@grad` is NOT A ROW HERE: argless, like
     * `@export`, with no table half at all — EVERYTHING it meant (the
     * straight-line fence, the VJP rules, the synthesis itself) needed the
     * declaration's own AST, so `typecheck.c`'s synthesize_grad_tasks owned
     * the whole attribute directly, the same way `@unique`/`@flags` have no
     * checker half, just the opposite reason (there "the rule is trivial";
     * here "the rule is the whole feature"). The C transform is retired in
     * favour of `stdlib/autograd.velo`'s `@grad` MACRO reached full parity with
     * it, deleted this row, and handed the name to the macro — an ordinary
     * `@macro` task like any other, so
     * `@grad` now falls through this table's lookup (as this row's own
     * comment describes) and resolves via `find_visible_macro`, exactly
     * like every other item-macro name, never a `g_attrs` row again.
     *
     * Argless, like `@unique`: nothing
     * about "is this a macro" needs an argument. By the time
     * `velo_lang_meta_check`'s decorator pass reaches a program's tasks, every
     * `@macro` one has already been expanded away and DROPPED from `items`
     * (the `@derive`/`drop_generics` pattern) — so this row is never actually
     * read there on a program that got as far as that pass; it still has to
     * exist so an EARLIER failure (a malformed macro) reports "unknown
     * attribute" only when `@macro` truly is unknown, never for this one. */
    {"macro", META_DECORATOR, META_POS_TASK, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@align[64]` on a struct: the C11 alignment its record is given
     * (`_Alignas`), and the boundary the arena hands its instances out on. The
     * argument is an INT literal, so the table only bounds the COUNT; that it
     * is a positive power of two — and within what the backend can honour — is
     * velo_lang_meta_align's, the way `@derive`'s target names are its own.
     * Whether it is at least the struct's NATURAL alignment needs the field
     * types, so that half is the checker's (the usual table split). */
    {"align", META_DECORATOR, META_POS_STRUCT, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@nocopy` on a struct: its instances own state a second struct may not
     * share, so `.copy()` of it, or of anything holding it, is refused.
     * Argless; the refusal needs the types, so it is the checker's
     * (tc_type_reaches_nocopy). */
    {VELO_LANG_META_NOCOPY, META_DECORATOR, META_POS_STRUCT, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@edges[left, right]` on a struct: WHICH self-typed fields are traversal
     * edges, and in what order. Without it every self-typed field is inferred
     * to be one — which is wrong for a `parent` back-pointer, where "walk this
     * subtree" silently becomes "walk the whole tree". Bare field names, like
     * `@derive`'s targets, not a string to re-parse. Whether the names resolve
     * to fields, and whether those fields are self-edges at all, needs the type
     * environment, so the CHECKER owns that half — the same split `@typeof`
     * draws. The cap is on EDGES, not fields — see
     * VELO_LANG_MAX_ITER_EDGES's doc. */
    {"edges", META_DECORATOR, META_POS_STRUCT, 1, VELO_LANG_MAX_ITER_EDGES,
     false, VELO_LANG_SEVERITY_NOTE},
    /* `@property` on a struct method taking only `self`: a read-only computed
     * field, read `s.area` (the checker rewrites the read into the call). */
    {"property", META_DECORATOR, META_POS_METHOD, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@staticmethod` on a struct method with no `self`: called on the type,
     * `P.make(...)`, never on a value; the checker hoists it into a task. */
    {"staticmethod", META_DECORATOR, META_POS_METHOD, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* The compile-time diagnostics. Each reports its message, verbatim, at the
     * line it is written on, as the compiler reads it — an `@compile_error` in
     * a module that cannot be built says so THERE, rather than leaving the
     * reader to infer it from the wreckage below. */
    {"compile_error", META_ACTION, META_POS_TOPLEVEL, 1, 1, true,
     VELO_LANG_SEVERITY_ERROR},
    {"compile_warning", META_ACTION, META_POS_TOPLEVEL, 1, 1, true,
     VELO_LANG_SEVERITY_WARNING},
    {"compile_note", META_ACTION, META_POS_TOPLEVEL, 1, 1, true,
     VELO_LANG_SEVERITY_NOTE},
    /* The compile-time EXPRESSIONS. `@typeof(x)` is the static type of `x` and
     * stands where a type does; `@typename(x)` is that type's NAME and stands
     * where a string does. Both are folded away by the checker — no backend
     * ever sees one — and neither takes a string literal: their argument is an
     * ordinary expression, which is never evaluated, only TYPED. */
    {"typeof", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    {"typename", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* The TYPE-INTROSPECTION expressions. Each takes a TYPE first (a name, or
     * a `@typeof(x)`), then a member name as a string — a split `string_args`
     * cannot say, so the checker validates each argument's role along with its
     * meaning. `@has_field` / `@has_method` fold to a bool; `@field_type` to
     * that field's declared type. The membership pair's optional THIRD
     * argument is the TYPE the member must also match — a field's declared
     * type for `@has_field`, a signature (a function type, `(int) -> int`)
     * for `@has_method`. */
    {"has_field", META_ACTION, META_POS_EXPR, 2, 3, false,
     VELO_LANG_SEVERITY_NOTE},
    {"has_method", META_ACTION, META_POS_EXPR, 2, 3, false,
     VELO_LANG_SEVERITY_NOTE},
    {"field_type", META_ACTION, META_POS_EXPR, 2, 2, false,
     VELO_LANG_SEVERITY_NOTE},
    /* The compile-time REFLECTION expressions. `@field(x, "name")` reads the
     * VALUE of a field — it takes an expression first, then the field name as a
     * string, and folds to the member access `x.name`. `@fields(T)` is a
     * struct's field NAMES: it takes a type, and is legal ONLY as the iterable
     * of an `@for` (a value position rejects it), so it never folds to a
     * runtime value. The two are the primitives an `@for f in @fields(T):`
     * loop is written in — the checker substitutes each field's name for `f`,
     * so `@field(x, f)` reads as `@field(x, "name")` per iteration. */
    {"field", META_ACTION, META_POS_EXPR, 2, 2, false, VELO_LANG_SEVERITY_NOTE},
    {"fields", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* The FUNCTION-TYPE introspections. Each takes a type — a
     * name, or a `@typeof(f)`. `@is_function` folds to a bool and so stands in
     * an `@if`; `@return_type` folds to a type and stands where one does. */
    {"is_function", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@has_signature(T)` — the GUARD for the two operators that read a
     * signature. Same shape as `@is_function`; it differs only in refusing the
     * opaque `Func`, which is exactly the difference that makes it usable as
     * one. */
    {"has_signature", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@parameter_types(T)` — an `@for`-only sequence, the shape `@fields`
     * established, but yielding TYPES rather than name strings. */
    {"parameter_types", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    {"return_type", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@sizeof(T)` / `@sizeof(x)` — the storage size, in bytes, of a value of
     * that type, folded to an int literal. Its argument is a TYPE or an
     * EXPRESSION (whichever was written; the checker tells them apart), and
     * WHICH sizes the language commits to is the checker's half — the size of a
     * struct is its field layout, which needs the type environment. */
    {"sizeof", META_ACTION, META_POS_EXPR, 1, 1, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@param("name", default)` — a compile-time PARAMETER, set by
     * `velo --param name=value`: the name (a string literal), then an optional
     * default literal. It is legal only as the whole value of a main-module
     * const with a scalar declared type; param.c folds it to a literal before
     * the type check (velo_lang_params_apply) and the checker refuses it
     * anywhere else. */
    {"param", META_ACTION, META_POS_EXPR, 1, 2, false, VELO_LANG_SEVERITY_NOTE},
    /* `@compile_assert(cond, "msg")` — reject the program with `msg` unless
     * the compile-time condition holds. CHECKED: the condition (the `@if`
     * condition grammar) needs the type environment, so the checker's own
     * pass evaluates it after signatures exist; fire_action passes over it. */
    {"compile_assert", META_ACTION, META_POS_TOPLEVEL, 2, 2, false,
     VELO_LANG_SEVERITY_ERROR, .checked = true},
    /* `@extern[header="h.h", name="c_sym", lib="libx.so"]` — bind a velo
     * declaration to a C symbol. On a (body-less) struct it is an OPAQUE handle
     * to the named C type; on a (body-less) task it is a foreign function the C
     * backend calls directly and the VM calls through libffi. Keyword-only (no
     * positional argument); the per-position required keys and their meaning
     * are velo_lang_meta_extern's, the way `@derive`'s targets are its own. */
    {"extern", META_DECORATOR, META_POS_TASK | META_POS_STRUCT, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE, .keys = extern_keys,
     .bool_keys = extern_bool_keys, .int_keys = extern_int_keys},
    /* `@native[name="popcount"]` — bind a body-less task to a row of the
     * BUILT-IN registry (velo/lang/native.h), the same table `len` and `abs`
     * live in. Unlike `@extern` this is not foreign code: there is no dlsym,
     * no libffi and no `header=`, so it works on MSVC and under
     * -DVELO_EXTERN=OFF, where a host-symbol `@extern` does not. The VM calls
     * the row's fn through VELO_OP_CALL_NATIVE and the C backend emits a
     * direct call to its cname, so both run the same C.
     *
     * It is how a stdlib module gets a C-backed function WITHOUT making it a
     * global builtin: the declaration lives in the module, so the ordinary
     * import rule scopes it. */
    {"native", META_DECORATOR, META_POS_TASK, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE, .keys = native_keys},
    /* `@export` on a task: `velo --emit-lib` gives it a C entry point in the
     * generated header, so a C host can call it as an ordinary function
     * (EMB1). Argless — the exported C name is derived from the source file's
     * stem and the task's own name, and a `name=` override is a recorded
     * follow-up rather than a knob nobody has needed yet.
     *
     * The decorator is the whole surface here; every RULE about what may be
     * exported is elsewhere, split the usual way. The signature whitelist
     * needs the type environment, so the CHECKER owns it (check_export_task,
     * typecheck.c) — reusing velo_lang_extern_scalar_ctype, the one copy of
     * "which velo types are C scalars at a boundary". Whether the task lowers
     * to a plain C symbol at all is the C BACKEND's (a task that parks is a
     * state machine, not a function), so the `--emit-lib` gate owns that. */
    {"export", META_DECORATOR, META_POS_TASK, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@module_task` on a task: `--emit-module` mints it as an entry of its
     * own, beside `main`, under its velo name. Argless. Everything else about
     * it needs the signature and the call graph, so the checker owns that half
     * (tc_check_module_task); the VM never reads it. */
    {"module_task", META_DECORATOR, META_POS_TASK, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE},
    /* `@test` on a task: a test, run by `velo --test` (docs/testing-dream.md
     * T1). The loader drops every one unless `--test` or a compiler query
     * asked (velo_lang_load_tests, velo_lang_load_rooted), so no test is
     * checked by, or reaches, a production build; its shape (no parameters,
     * `None` or `None ! E`) is the checker's (tc_check_test_task).
     * `deadline=<duration>` bounds the test's Domain (the runner's, in
     * src/velo/main_test.c), `memory=<size>` its native run's budget and
     * `memory_vm=<size>` its VM run's (the floor is tc_check_test_task's). */
    {"test", META_DECORATOR, META_POS_TASK, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE, .int_keys = test_int_keys,
     .duration_keys = test_duration_keys},
    /* `@facts[parks=0, native=True, rewinds=True, uses=none]` on a task or a
     * method: compiler facts as a contract (docs/testing-dream.md T16). The
     * surface and the values are the meta layer's (velo_lang_meta_facts);
     * whether each fact HOLDS is decided by the pass that decides it, so the
     * check runs where they run: velo_lang_facts_check, from every C-backend
     * compile, never from a plain run. */
    {"facts", META_DECORATOR, META_POS_TASK | META_POS_METHOD, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE, .bool_keys = facts_bool_keys,
     .int_keys = facts_int_keys, .name_keys = facts_name_keys},
    /* `@abi[prefix="myns"]` above a module's docstring — the C symbol prefix
     * every name this UNIT emits carries, replacing the default `velo_user_`.
     *
     * MODULE-position, because the thing it names is a property of the
     * compiled unit rather than of any one declaration: `--emit-c` /
     * `--emit-lib` / `--emit-module` each produce one translation unit, and a
     * per-task prefix would be a namespace with holes in it. It is also why
     * only the MAIN module's copy can mean anything — the loader keeps every
     * module's declarations and not the modules, so an imported module's
     * `@abi` would be silently dead, and loader.c refuses it there by name
     * rather than dropping it.
     *
     * Keyword-only (`keys` with max_args 0), so the surface pass answers a
     * positional `@abi["myns"]` with "takes only keyword arguments" instead of
     * accepting an argument whose meaning would then be positional-by-luck as
     * the family grows. What a value may BE lives in
     * velo_lang_meta_abi_prefix and, under it, velo_mangle_user_prefix_reason
     * — the same split `@extern` uses, and for the same reason: the rule
     * belongs beside the minting joint it has to avoid. */
    {"abi", META_DECORATOR, META_POS_MODULE, 0, 0, false,
     VELO_LANG_SEVERITY_NOTE, .keys = abi_keys},
};
#define VELO_META_ATTR_COUNT (sizeof(g_attrs) / sizeof(g_attrs[0]))

void
meta_fail(meta_t *m, velo_error_code_t code, const velo_ast_node_t *at,
          const char *fmt, ...)
{
    if (m->failed) {
        return;
    }
    m->failed = true;
    m->error = code;
    m->fail_mod = m->mod;
    m->line = at != NULL ? at->line : 0;
    m->col = at != NULL ? at->col : 0;
    va_list ap;
    va_start(ap, fmt);
    // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
    vsnprintf(m->msg, sizeof(m->msg), fmt, ap);
    va_end(ap);
}

static const meta_attr_t *
attr_lookup(const char *name, uint32_t len)
{
    for (size_t i = 0; i < VELO_META_ATTR_COUNT; i++) {
        if (strlen(g_attrs[i].name) == len &&
            strncmp(g_attrs[i].name, name, len) == 0) {
            return &g_attrs[i];
        }
    }
    return NULL;
}

/* Where @p attr belongs, phrased to finish the sentence "write it as
 * '@name(...)' …" / "it belongs …". */
static const char *
pos_hint(const meta_attr_t *attr)
{
    if ((attr->positions & META_POS_EXPR) != 0) {
        return "inside an expression or a type";
    }
    if ((attr->positions & META_POS_TOPLEVEL) != 0) {
        return "among the declarations, where it fires";
    }
    if ((attr->positions & META_POS_STRUCT) != 0) {
        if ((attr->positions & META_POS_SUM) != 0) {
            return "above the struct, enum or sum type it decorates";
        }
        return (attr->positions & META_POS_ENUM) != 0
                   ? "above the struct or enum it decorates"
                   : "above the struct it decorates";
    }
    if ((attr->positions & META_POS_ENUM) != 0) {
        return "above the enum it decorates";
    }
    if ((attr->positions & META_POS_METHOD) != 0) {
        return "above the struct method it decorates";
    }
    /* MODULE-ONLY needs its own arm, because the catch-all below says "task or
     * module" — which for `@abi` names a position that is refused, and the
     * hint a user follows should not be one the checker then rejects. */
    if (attr->positions == META_POS_MODULE) {
        return "above the module's docstring, at the top of the file";
    }
    return "above the task or module it decorates";
}

/* The bracket the author wrote must be the form the table declares — `(…)`
 * invokes, `[…]` (or nothing) annotates. It is the whole distinction between
 * the two `@` forms, so the error need only name the one to write.
 *
 * One case is NOT reported here: an action in a DECORATOR SLOT. There the fault
 * is the attribute's POSITION rather than its bracket (it decorates nothing at
 * all), so check_attr catches it first and says that instead. */
static bool
check_form(meta_t *m, const velo_ast_node_t *meta, const meta_attr_t *attr)
{
    meta_form_t written = meta->flag ? META_ACTION : META_DECORATOR;
    if (written == attr->form) {
        return true;
    }
    if (attr->form == META_DECORATOR) {
        meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                  "'@%s' is a decorator: write '@%s[...]', which attaches to "
                  "the declaration below it",
                  attr->name, attr->name);
    } else {
        meta_fail(
            m, VELO_ERROR_LANG_TYPE, meta,
            "'@%s' is invoked by the compiler: write '@%s(...)', with the "
            "parens that say so",
            attr->name, attr->name);
    }
    return false;
}

/* Is @p name (length @p len) one of @p attr's declared keyword keys? */
static bool
names_contain(const char *const *names, const char *name, uint32_t len)
{
    if (names == NULL) {
        return false;
    }
    for (size_t i = 0; names[i] != NULL; i++) {
        if (strlen(names[i]) == len && strncmp(names[i], name, len) == 0) {
            return true;
        }
    }
    return false;
}

static bool
key_allowed(const meta_attr_t *attr, const char *name, uint32_t len)
{
    return names_contain(attr->keys, name, len) ||
           names_contain(attr->bool_keys, name, len) ||
           names_contain(attr->int_keys, name, len) ||
           names_contain(attr->name_keys, name, len) ||
           names_contain(attr->duration_keys, name, len);
}

/* Whether @p name is a BOOLEAN-valued key (value must be True/False), vs a
 * string-valued one. */
static bool
key_is_bool(const meta_attr_t *attr, const char *name, uint32_t len)
{
    return names_contain(attr->bool_keys, name, len);
}

/* Whether @p name is an INTEGER-valued key (value must be an int literal). */
static bool
key_is_int(const meta_attr_t *attr, const char *name, uint32_t len)
{
    return names_contain(attr->int_keys, name, len);
}

/* Whether @p name is a NAME-valued key (a bare name or a list of them). */
static bool
key_is_name(const meta_attr_t *attr, const char *name, uint32_t len)
{
    return names_contain(attr->name_keys, name, len);
}

/* Whether @p name is a DURATION-valued key (a duration literal). */
static bool
key_is_duration(const meta_attr_t *attr, const char *name, uint32_t len)
{
    return names_contain(attr->duration_keys, name, len);
}

/* A name-valued key's value: a bare name, or a list of bare names. */
static bool
value_is_names(const velo_ast_node_t *v)
{
    if (v == NULL) {
        return false;
    }
    if (v->kind == VELO_AST_IDENT) {
        return true;
    }
    if (v->kind != VELO_AST_LIST || v->items.count == 0) {
        return false;
    }
    for (size_t i = 0; i < v->items.count; i++) {
        if (v->items.items[i]->kind != VELO_AST_IDENT) {
            return false;
        }
    }
    return true;
}

/* Validate one keyword argument (@p idx into @p meta->items) against its row:
 * an attribute that declares no keys of any kind rejects every keyword;
 * otherwise the key must be a declared one, its value the declared literal
 * KIND (string, bool, int, name or duration — the five kwarg kinds), and not a
 * repeat of an earlier key. The per-position REQUIRED set is checked later, by
 * velo_lang_meta_extern. */
static bool
check_kwarg(meta_t *m, const velo_ast_node_t *meta, const meta_attr_t *attr,
            size_t idx)
{
    const velo_ast_node_t *arg = meta->items.items[idx];
    if (attr->keys == NULL && attr->bool_keys == NULL &&
        attr->int_keys == NULL && attr->name_keys == NULL &&
        attr->duration_keys == NULL) {
        /* Every kind, not just the string list: a row declaring only
         * bool/int/name keys (`@facts`) would otherwise reject its own keys
         * here. */
        meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                  "'@%s' takes no keyword arguments, but '%.*s' was given",
                  attr->name, (int)arg->text_len, arg->text);
        return false;
    }
    if (!key_allowed(attr, arg->text, arg->text_len)) {
        meta_fail(m, VELO_ERROR_LANG_TYPE, arg, "'@%s' has no keyword '%.*s'",
                  attr->name, (int)arg->text_len, arg->text);
        return false;
    }
    if (key_is_bool(attr, arg->text, arg->text_len)) {
        if (arg->a == NULL || arg->a->kind != VELO_AST_BOOL) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s[%.*s=...]' takes True or False", attr->name,
                      (int)arg->text_len, arg->text);
            return false;
        }
    } else if (key_is_int(attr, arg->text, arg->text_len)) {
        /* NOTE a negative like ticks=-1 arrives as a UNARY node, not an
         * INT literal, so it is rejected HERE with this message; the
         * meaning pass's positivity rule catches the in-kind zero. */
        if (arg->a == NULL || arg->a->kind != VELO_AST_INT) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s[%.*s=...]' takes an integer literal", attr->name,
                      (int)arg->text_len, arg->text);
            return false;
        }
    } else if (key_is_duration(attr, arg->text, arg->text_len)) {
        /* A duration literal, or None for no bound; a 0 would expire at
         * once, so it is refused as `Domain(0ms)` faults. */
        int64_t dms = 0;
        bool none = arg->a != NULL && arg->a->kind == VELO_AST_NONE;
        if (!none && (arg->a == NULL || arg->a->kind != VELO_AST_DURATION)) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s[%.*s=...]' takes a duration literal (200ms, 10s) "
                      "or None",
                      attr->name, (int)arg->text_len, arg->text);
            return false;
        }
        if (!none &&
            velo_lang_parse_duration_ms(arg->a->text, arg->a->text_len, &dms) &&
            dms == 0) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s[%.*s=%.*s]' would expire at once; write None for "
                      "no bound",
                      attr->name, (int)arg->text_len, arg->text,
                      (int)arg->a->text_len, arg->a->text);
            return false;
        }
    } else if (key_is_name(attr, arg->text, arg->text_len)) {
        if (!value_is_names(arg->a)) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s[%.*s=...]' takes a name or a list of names",
                      attr->name, (int)arg->text_len, arg->text);
            return false;
        }
    } else if (arg->a == NULL || arg->a->kind != VELO_AST_STRING) {
        meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                  "'@%s[%.*s=...]' takes a string literal", attr->name,
                  (int)arg->text_len, arg->text);
        return false;
    }
    for (size_t k = 0; k < idx; k++) {
        const velo_ast_node_t *prev = meta->items.items[k];
        if (prev->kind == VELO_AST_KWARG && prev->text_len == arg->text_len &&
            strncmp(prev->text, arg->text, arg->text_len) == 0) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s' has duplicate keyword '%.*s'", attr->name,
                      (int)arg->text_len, arg->text);
            return false;
        }
    }
    return true;
}

/* Validate @p meta's arguments against its row: keyword arguments (against the
 * row's keys, via check_kwarg), and the count and — where the row says so —
 * string-literal-ness of the POSITIONAL ones. A keyword-only attribute (one
 * with keys and min/max 0) rejects a positional argument outright. */
static bool
check_args(meta_t *m, const velo_ast_node_t *meta, const meta_attr_t *attr)
{
    int npos = 0;
    for (size_t i = 0; i < meta->items.count; i++) {
        const velo_ast_node_t *arg = meta->items.items[i];
        if (arg->kind == VELO_AST_KWARG) {
            if (!check_kwarg(m, meta, attr, i)) {
                return false;
            }
            continue;
        }
        if (attr->keys != NULL && attr->max_args == 0) {
            /* The example key is the ROW's own first one, not a literal.
             * A literal `header="..."` (`@extern`'s key) would answer
             * `@abi["myns"]` with an example of
             * a key `@abi` does not have. A hint naming a
             * keyword the attribute would then reject is worse than no hint. */
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s' takes only keyword arguments (e.g. %s=\"...\"),"
                      " not a positional one",
                      attr->name,
                      attr->keys[0] != NULL ? attr->keys[0] : "key");
            return false;
        }
        npos++;
        if (attr->string_args && arg->kind != VELO_AST_STRING) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, arg,
                      "'@%s' takes a string literal", attr->name);
            return false;
        }
    }
    if (npos < attr->min_args || npos > attr->max_args) {
        if (attr->min_args == attr->max_args) {
            meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                      "'@%s' takes exactly %d argument%s, but %d were given",
                      attr->name, attr->min_args,
                      attr->min_args == 1 ? "" : "s", npos);
        } else {
            meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                      "'@%s' takes %d to %d arguments, but %d were given",
                      attr->name, attr->min_args, attr->max_args, npos);
        }
        return false;
    }
    return true;
}

/* Validate one attribute against its table row, given the position @p at it was
 * written in. Every `@` site goes through here, so the table — not the grammar,
 * and not the caller — is what decides where each attribute is allowed. */
static const meta_attr_t *
check_attr(meta_t *m, const velo_ast_node_t *meta, meta_pos_t at)
{
    const meta_attr_t *attr = attr_lookup(meta->text, meta->text_len);
    if (attr == NULL) {
        meta_fail(m, VELO_ERROR_LANG_TYPE, meta, "unknown attribute '@%.*s'",
                  (int)meta->text_len, meta->text);
        return NULL;
    }
    bool decorator_slot =
        (at & (META_POS_MODULE | META_POS_TASK | META_POS_STRUCT)) != 0;
    if (decorator_slot && attr->form == META_ACTION) {
        /* An invoked attribute reached a DECORATOR slot: written
         * `@compile_error[...]` above a task (the bracket says decorator), or
         * written in either form above the module docstring (a slot that is
         * DEFINED by what it decorates). Either way it decorates nothing, so
         * say where it belongs rather than merely that it cannot go here. */
        meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                  "'@%s' is an action and decorates nothing: write it as "
                  "'@%s(...)' %s",
                  attr->name, attr->name, pos_hint(attr));
        return NULL;
    }
    if (!check_form(m, meta, attr)) {
        return NULL;
    }
    if ((attr->positions & (unsigned)at) == 0) {
        meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                  "'@%s' cannot be used here: it belongs %s", attr->name,
                  pos_hint(attr));
        return NULL;
    }
    if (!check_args(m, meta, attr)) {
        return NULL;
    }
    return attr;
}

/* Record @p task as deprecated, with the (unescaped) message its attribute
 * carried — or "" for a bare `@deprecated`. */
static bool
push_deprecation(meta_t *m, const velo_ast_node_t *task,
                 const velo_ast_node_t *meta)
{
    char *msg = NULL;
    if (meta->items.count > 0) {
        const velo_ast_node_t *arg = meta->items.items[0];
        size_t len = 0;
        if (!velo_lang_string_unescape(arg->text, arg->text_len, &msg, &len)) {
            meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
            return false;
        }
    } else {
        msg = calloc(1, 1);
        if (msg == NULL) {
            meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
            return false;
        }
    }
    deprecation_t *grown =
        realloc(m->deps, (m->ndeps + 1) * sizeof(deprecation_t));
    if (grown == NULL) {
        free(msg);
        meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, meta, "out of memory");
        return false;
    }
    m->deps = grown;
    m->deps[m->ndeps].task = task;
    m->deps[m->ndeps].msg = msg;
    m->ndeps++;
    return true;
}

/* Validate every attribute on @p decl (a task, or a PROGRAM = the module
 * itself): each must be a known form, allowed in this position, well-formed,
 * and applied at most once — the second copy of one attribute would be silently
 * dead, since everything downstream reads the first. */
static bool
check_metas(meta_t *m, const velo_ast_node_t *decl, bool on_module)
{
    for (size_t i = 0; i < decl->metas.count && !m->failed; i++) {
        const velo_ast_node_t *meta = decl->metas.items[i];
        if (check_attr(m, meta, on_module ? META_POS_MODULE : META_POS_TASK) ==
            NULL) {
            return false;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *prev = decl->metas.items[k];
            if (prev->text_len == meta->text_len &&
                strncmp(prev->text, meta->text, meta->text_len) == 0) {
                meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                          "duplicate attribute '@%.*s'", (int)meta->text_len,
                          meta->text);
                return false;
            }
        }
    }
    return !m->failed;
}

/* Pass 1: validate a task's attributes and record what they declare. */
static void
apply_metas(meta_t *m, const velo_ast_node_t *task)
{
    if (!check_metas(m, task, false)) {
        return;
    }
    for (size_t i = 0; i < task->metas.count && !m->failed; i++) {
        const velo_ast_node_t *meta = task->metas.items[i];
        /* Only `@deprecated` records a deprecation here; `@extern` is also a
         * valid task decorator but its meaning is velo_lang_meta_extern's, read
         * later — not every accepted task meta is a deprecation. */
        if (meta->text_len == 10 &&
            strncmp(meta->text, "deprecated", 10) == 0) {
            if (!push_deprecation(m, task, meta)) {
                return;
            }
        }
    }
}

/* Raise the "module is deprecated" warning at one use site: an import of the
 * module (@p name = the imported module's name, @p in_path = the file that
 * import is in) or the running of the module itself (@p name / @p in_path NULL
 * — the rendered diagnostic already names the file being compiled). @p dep is
 * the attribute's message lexeme, empty for a bare `@deprecated`. false only on
 * allocation failure. */
static bool
diag_module_deprecated(velo_lang_diag_list_t *diags, const char *name,
                       uint32_t name_len, const char *in_path, uint32_t line,
                       uint32_t col, const char *dep, uint32_t dep_len)
{
    char *msg = NULL;
    if (dep_len > 0) {
        size_t len = 0;
        if (!velo_lang_string_unescape(dep, dep_len, &msg, &len)) {
            return false;
        }
    }
    /* An empty message says nothing, so it reads as a bare `@deprecated` rather
     * than as a diagnostic trailing an empty colon. */
    const char *why = (msg != NULL && msg[0] != '\0') ? msg : NULL;
    bool ok;
    if (name != NULL) {
        ok = why != NULL
                 ? velo_lang_diag_add_in(diags, in_path,
                                         VELO_LANG_SEVERITY_WARNING,
                                         VELO_ERROR_LANG_TYPE, line, col,
                                         "module '%.*s' is deprecated: %s",
                                         (int)name_len, name, why)
                 : velo_lang_diag_add_in(
                       diags, in_path, VELO_LANG_SEVERITY_WARNING,
                       VELO_ERROR_LANG_TYPE, line, col,
                       "module '%.*s' is deprecated", (int)name_len, name);
    } else {
        ok = why != NULL
                 ? velo_lang_diag_add_in(diags, in_path,
                                         VELO_LANG_SEVERITY_WARNING,
                                         VELO_ERROR_LANG_TYPE, line, col,
                                         "this module is deprecated: %s", why)
                 : velo_lang_diag_add_in(diags, in_path,
                                         VELO_LANG_SEVERITY_WARNING,
                                         VELO_ERROR_LANG_TYPE, line, col,
                                         "this module is deprecated");
    }
    free(msg);
    return ok;
}

bool
velo_lang_meta_warn_module_renamed(const char *old_name, uint32_t old_len,
                                   const char *new_name, const char *removed_in,
                                   bool from_form, const char *in_path,
                                   uint32_t line, uint32_t col,
                                   velo_lang_diag_list_t *diags)
{
    /* A `from cuda import X` becomes `from gpu.cuda import X`; an `import
     * cuda` becomes `from gpu import cuda`, which keeps every `cuda.x` use
     * as written. */
    const char *dot = strrchr(new_name, '.');
    if (from_form) {
        return velo_lang_diag_add_in(
            diags, in_path, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_TYPE,
            line, col,
            "module '%.*s' is deprecated: renamed to %s; write `from %s "
            "import ...` (the old name is removed in %s)",
            (int)old_len, old_name, new_name, new_name, removed_in);
    }
    if (dot == NULL) {
        return velo_lang_diag_add_in(
            diags, in_path, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_TYPE,
            line, col,
            "module '%.*s' is deprecated: renamed to %s (the old name is "
            "removed in %s)",
            (int)old_len, old_name, new_name, removed_in);
    }
    /* `import velo` -> `velo.core`: the old name is the new path's parent
     * package, so `from velo import core` would rebind its uses; an alias
     * keeps them. */
    if ((size_t)(dot - new_name) == old_len &&
        memcmp(new_name, old_name, old_len) == 0) {
        return velo_lang_diag_add_in(
            diags, in_path, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_TYPE,
            line, col,
            "module '%.*s' is deprecated: renamed to %s; write `import %s as "
            "%.*s` (the old name is removed in %s)",
            (int)old_len, old_name, new_name, new_name, (int)old_len, old_name,
            removed_in);
    }
    return velo_lang_diag_add_in(
        diags, in_path, VELO_LANG_SEVERITY_WARNING, VELO_ERROR_LANG_TYPE, line,
        col,
        "module '%.*s' is deprecated: renamed to %s; write `from %.*s import "
        "%s` (the old name is removed in %s)",
        (int)old_len, old_name, new_name, (int)(dot - new_name), new_name,
        dot + 1, removed_in);
}

/* The deprecation of the task named @p name / @p len, or NULL.
 *
 * The match is by NAME, with no scope resolution: a local variable that shadows
 * a deprecated task's name would warn, and a deprecated task passed as a value
 * (never called) would not. Both are acceptable for the first `@` form — a task
 * name is a global in domain.velo — and closing them needs the checker's symbol
 * table, which the layer would otherwise not depend on. */
static const deprecation_t *
deprecation_of(const meta_t *m, const char *name, uint32_t len)
{
    for (size_t i = 0; i < m->ndeps; i++) {
        const velo_ast_node_t *task = m->deps[i].task;
        if (task->text_len == len && strncmp(task->text, name, len) == 0) {
            return &m->deps[i];
        }
    }
    return NULL;
}

/* Is @p decl (a task, or a struct method) itself code on its way out — either
 * it carries `@deprecated`, or the module it belongs to does? Its uses of other
 * deprecated tasks then do not warn: that is the C/C++ rule, and it is what
 * lets a phased removal proceed without the code being removed shouting about
 * the code being removed. @p mdep is the deprecation of the module being
 * checked; an IMPORTED declaration's own module is on its @c mod_dep (which @c
 * mod_doc marks as present). */
static bool
in_deprecated_code(const meta_t *m, const velo_ast_node_t *decl,
                   const char *mdep)
{
    if (deprecation_of(m, decl->text, decl->text_len) != NULL) {
        return true;
    }
    return (decl->mod_doc != NULL ? decl->mod_dep : mdep) != NULL;
}

/* Pass 2: warn at every call to a deprecated task. Recurses the whole subtree,
 * so a call under a `spawn` / inside an expression is reached the same way. */
static void
warn_uses(meta_t *m, const velo_ast_node_t *node)
{
    if (node == NULL || m->failed) {
        return;
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->a->kind == VELO_AST_IDENT) {
        const deprecation_t *dep =
            deprecation_of(m, node->a->text, node->a->text_len);
        if (dep != NULL) {
            bool ok =
                dep->msg[0] != '\0'
                    ? velo_lang_diag_add(
                          m->diags, VELO_LANG_SEVERITY_WARNING,
                          VELO_ERROR_LANG_TYPE, node->line, node->col,
                          "task '%.*s' is deprecated: %s",
                          (int)node->a->text_len, node->a->text, dep->msg)
                    : velo_lang_diag_add(m->diags, VELO_LANG_SEVERITY_WARNING,
                                         VELO_ERROR_LANG_TYPE, node->line,
                                         node->col, "task '%.*s' is deprecated",
                                         (int)node->a->text_len, node->a->text);
            if (!ok) {
                meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
                return;
            }
        }
    }
    if (velo_ast_is_chain(node)) {
        /* A flat operator chain: its children in a loop. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(node, &kids, &nk)) {
            meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            return;
        }
        for (size_t i = 0; i < nk && !m->failed; i++) {
            warn_uses(m, kids[i]);
        }
        free((void *)kids);
        return;
    }
    warn_uses(m, node->a);
    warn_uses(m, node->b);
    warn_uses(m, node->c);
    for (size_t i = 0; i < node->items.count && !m->failed; i++) {
        warn_uses(m, node->items.items[i]);
    }
}

bool
velo_lang_meta_action_checked(const velo_ast_node_t *action)
{
    if (action == NULL || action->kind != VELO_AST_META) {
        return false;
    }
    const meta_attr_t *attr = attr_lookup(action->text, action->text_len);
    return attr != NULL && attr->checked;
}

const velo_ast_node_t *
velo_lang_meta_edges(const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL) {
        return NULL;
    }
    for (size_t i = 0; i < sdecl->metas.count; i++) {
        const velo_ast_node_t *meta = sdecl->metas.items[i];
        if (meta->text_len == 5 && strncmp(meta->text, "edges", 5) == 0) {
            return meta;
        }
    }
    return NULL;
}

const char *
velo_lang_meta_deprecated(const velo_ast_node_t *decl, uint32_t *out_len)
{
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (decl == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *meta = decl->metas.items[i];
        if (meta->text_len != strlen("deprecated") ||
            strncmp(meta->text, "deprecated", meta->text_len) != 0) {
            continue;
        }
        const velo_ast_node_t *arg =
            meta->items.count > 0 ? meta->items.items[0] : NULL;
        /* A bare `@deprecated` deprecates without a message. The kind guard is
         * not redundant: velo_lang_meta_check rejects a non-string argument,
         * but this is a public entry taking a bare AST, and handing a
         * non-string lexeme to the string unescaper (which strips the quotes)
         * would yield a garbage message rather than a diagnostic. */
        if (arg == NULL || arg->kind != VELO_AST_STRING) {
            return "";
        }
        if (out_len != NULL) {
            *out_len = arg->text_len;
        }
        return arg->text;
    }
    return NULL;
}

velo_enum_str_form_t
velo_lang_enum_str_form(const velo_ast_node_t *edecl)
{
    uint32_t mask = 0;
    if (edecl == NULL || edecl->kind != VELO_AST_ENUM_DECL) {
        return VELO_ENUM_STR_NONE;
    }
    if (velo_lang_meta_enum_derives(edecl, &mask, NULL) == VELO_SUCCESS &&
        (mask & (VELO_LANG_META_DERIVE_NAME | VELO_LANG_META_DERIVE_STR)) !=
            0) {
        return VELO_ENUM_STR_NAME_TASK;
    }
    if (edecl->b != NULL) {
        for (size_t i = 0; i < edecl->b->items.count; i++) {
            const velo_ast_node_t *m = edecl->b->items.items[i];
            if (m->text_len == 7 && memcmp(m->text, "__str__", 7) == 0) {
                return VELO_ENUM_STR_METHOD;
            }
        }
    }
    return VELO_ENUM_STR_NAME_TASK; /* the default text, `Color.GREEN` */
}

velo_error_code_t
velo_lang_meta_enum_derives(const velo_ast_node_t *edecl, uint32_t *out,
                            velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = 0;
    }
    if (edecl == NULL || edecl->kind != VELO_AST_ENUM_DECL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    uint32_t mask = 0;
    for (size_t i = 0; i < edecl->metas.count && !m.failed; i++) {
        const velo_ast_node_t *meta = edecl->metas.items[i];
        if (check_attr(&m, meta, META_POS_ENUM) == NULL) {
            break;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *prev = edecl->metas.items[k];
            if (prev->text_len == meta->text_len &&
                strncmp(prev->text, meta->text, meta->text_len) == 0) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                          "duplicate attribute '@%.*s'", (int)meta->text_len,
                          meta->text);
                break;
            }
        }
        if (meta->text_len == 6 && strncmp(meta->text, "unique", 6) == 0) {
            mask |= VELO_LANG_META_ENUM_UNIQUE;
            continue;
        }
        if (meta->text_len == 5 && strncmp(meta->text, "flags", 5) == 0) {
            mask |= VELO_LANG_META_ENUM_FLAGS;
            continue;
        }
        if (!(meta->text_len == 6 && strncmp(meta->text, "derive", 6) == 0)) {
            continue;
        }
        for (size_t a = 0; a < meta->items.count && !m.failed; a++) {
            const velo_ast_node_t *arg = meta->items.items[a];
            if (arg->kind != VELO_AST_IDENT) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                          "'@derive' takes bare target names, like "
                          "'@derive[name]' — not a string or other "
                          "expression");
                break;
            }
            if (arg->text_len == 4 && strncmp(arg->text, "name", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_NAME;
            } else if (arg->text_len == 3 &&
                       strncmp(arg->text, "str", 3) == 0) {
                /* A STR ENUM: each member declares the string `str(v)` and an
                 * f-string render, instead of its identifier. The same
                 * synthesized name-task machinery `name` uses — only the
                 * literal differs — so the runtime value stays the member's
                 * ordinal and match / dict keys / `@flags` are untouched. */
                mask |= VELO_LANG_META_DERIVE_STR;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "json", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_JSON;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "toml", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_TOML;
            } else if (arg->text_len == 3 &&
                       strncmp(arg->text, "csv", 3) == 0) {
                mask |= VELO_LANG_META_DERIVE_CSV;
            } else {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                          "'@derive' on an enum cannot derive '%.*s' — the "
                          "enum targets are: name, str, json, toml, csv",
                          (int)arg->text_len, arg->text);
            }
        }
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        *out = mask;
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_meta_sum_derives(const velo_ast_node_t *sumdecl, uint32_t *out,
                           velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = 0;
    }
    if (sumdecl == NULL || sumdecl->kind != VELO_AST_SUM_DECL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    uint32_t mask = 0;
    for (size_t i = 0; i < sumdecl->metas.count && !m.failed; i++) {
        const velo_ast_node_t *meta = sumdecl->metas.items[i];
        if (check_attr(&m, meta, META_POS_SUM) == NULL) {
            break;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *prev = sumdecl->metas.items[k];
            if (prev->text_len == meta->text_len &&
                strncmp(prev->text, meta->text, meta->text_len) == 0) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                          "duplicate attribute '@%.*s'", (int)meta->text_len,
                          meta->text);
                break;
            }
        }
        for (size_t a = 0; a < meta->items.count && !m.failed; a++) {
            const velo_ast_node_t *arg = meta->items.items[a];
            if (arg->kind != VELO_AST_IDENT) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                          "'@derive' takes bare target names, like "
                          "'@derive[json]' — not a string or other "
                          "expression");
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "json", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_JSON;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "toml", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_TOML;
            } else {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                          "'@derive' on a sum type cannot derive '%.*s' — "
                          "the sum type targets are: json, toml",
                          (int)arg->text_len, arg->text);
            }
        }
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        *out = mask;
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_meta_method_attrs(const velo_ast_node_t *method, uint32_t *out,
                            velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = 0;
    }
    if (method == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    uint32_t mask = 0;
    for (size_t i = 0; i < method->metas.count && !m.failed; i++) {
        const velo_ast_node_t *meta = method->metas.items[i];
        if (check_attr(&m, meta, META_POS_METHOD) == NULL) {
            break;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *prev = method->metas.items[k];
            if (prev->text_len == meta->text_len &&
                strncmp(prev->text, meta->text, meta->text_len) == 0) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                          "duplicate attribute '@%.*s'", (int)meta->text_len,
                          meta->text);
                break;
            }
        }
        if (!m.failed && meta->text_len == 8 &&
            strncmp(meta->text, "property", 8) == 0) {
            mask |= VELO_LANG_META_METHOD_PROPERTY;
        }
        if (!m.failed && meta->text_len == 12 &&
            strncmp(meta->text, "staticmethod", 12) == 0) {
            mask |= VELO_LANG_META_METHOD_STATIC;
        }
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        *out = mask;
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_meta_derives(const velo_ast_node_t *sdecl, uint32_t *out,
                       velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = 0;
    }
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    uint32_t mask = 0;
    /* An ORDER word (`preorder`/`postorder`) qualifies `iter`; on its own it
     * names no target, so it is tracked separately and rejected below. */
    bool order_seen = false;
    for (size_t i = 0; i < sdecl->metas.count && !m.failed; i++) {
        const velo_ast_node_t *meta = sdecl->metas.items[i];
        /* The table decides what may decorate a struct — today only `@derive`;
         * anything else (a `@deprecated`, a misplaced action) is named and
         * rejected here, at the struct position. */
        if (check_attr(&m, meta, META_POS_STRUCT) == NULL) {
            break;
        }
        for (size_t k = 0; k < i; k++) {
            const velo_ast_node_t *prev = sdecl->metas.items[k];
            if (prev->text_len == meta->text_len &&
                strncmp(prev->text, meta->text, meta->text_len) == 0) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                          "duplicate attribute '@%.*s'", (int)meta->text_len,
                          meta->text);
                break;
            }
        }
        /* `@derive` and `@extern` both decorate a struct; check_attr validated
         * either at this position (and `@extern`'s keyword args with it). Only
         * `@derive` contributes a target mask — skip anything else, its meaning
         * is read elsewhere (velo_lang_meta_extern). */
        if (!(meta->text_len == 6 && strncmp(meta->text, "derive", 6) == 0)) {
            continue;
        }
        /* Each `@derive` argument must be a bare identifier naming a known
         * target — a string literal, or an unknown name, is an error. */
        for (size_t a = 0; a < meta->items.count && !m.failed; a++) {
            const velo_ast_node_t *arg = meta->items.items[a];
            if (arg->kind != VELO_AST_IDENT) {
                meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                          "'@derive' takes bare target names, like "
                          "'@derive[str]' — not a string or other expression");
                break;
            }
            if (arg->text_len == 3 && strncmp(arg->text, "str", 3) == 0) {
                mask |= VELO_LANG_META_DERIVE_STR;
            } else if (arg->text_len == 2 && strncmp(arg->text, "eq", 2) == 0) {
                mask |= VELO_LANG_META_DERIVE_EQ;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "hash", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_HASH;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "iter", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_ITER;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "json", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_JSON;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "toml", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_TOML;
            } else if (arg->text_len == 3 &&
                       strncmp(arg->text, "csv", 3) == 0) {
                mask |= VELO_LANG_META_DERIVE_CSV;
            } else if (arg->text_len == 8 &&
                       strncmp(arg->text, "preorder", 8) == 0) {
                /* The default; naming it is allowed so the intent can be
                 * written down next to a sibling struct that says postorder. */
                mask |= VELO_LANG_META_DERIVE_PREORDER;
                order_seen = true;
            } else if (arg->text_len == 9 &&
                       strncmp(arg->text, "postorder", 9) == 0) {
                mask |= VELO_LANG_META_DERIVE_POSTORDER;
                order_seen = true;
            } else if (arg->text_len == 4 &&
                       strncmp(arg->text, "tree", 4) == 0) {
                mask |= VELO_LANG_META_DERIVE_TREE;
                order_seen = true;
            } else if (arg->text_len == 5 &&
                       strncmp(arg->text, "graph", 5) == 0) {
                mask |= VELO_LANG_META_DERIVE_GRAPH;
                order_seen = true;
            } else if (arg->text_len == 3 &&
                       strncmp(arg->text, "bfs", 3) == 0) {
                mask |= VELO_LANG_META_DERIVE_BFS;
                order_seen = true;
            } else if (arg->text_len == 3 &&
                       strncmp(arg->text, "dfs", 3) == 0) {
                mask |= VELO_LANG_META_DERIVE_DFS;
                order_seen = true;
            } else {
                meta_fail(
                    &m, VELO_ERROR_LANG_TYPE, arg,
                    "'@derive' cannot derive '%.*s' — the targets are: "
                    "str, eq, hash, json, toml, csv, iter (with tree / graph, "
                    "dfs / bfs and preorder / postorder)",
                    (int)arg->text_len, arg->text);
            }
        }
    }
    /* An order word qualifies `iter` and means nothing without it — say so here
     * rather than silently deriving nothing. */
    if (!m.failed && order_seen && (mask & VELO_LANG_META_DERIVE_ITER) == 0) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, sdecl,
                  "'@derive' on '%.*s': a walk modifier "
                  "('tree'/'graph'/'dfs'/'bfs'/'preorder'/'postorder') "
                  "qualifies 'iter' — write '@derive[iter, postorder]'",
                  (int)sdecl->text_len, sdecl->text);
    }
    /* Each pair names opposite walks; asking for both says nothing. */
    if (!m.failed && (mask & VELO_LANG_META_DERIVE_TREE) != 0 &&
        (mask & VELO_LANG_META_DERIVE_GRAPH) != 0) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, sdecl,
                  "'@derive[iter]' on '%.*s': 'tree' and 'graph' are opposite "
                  "walks — pick one ('graph' is the default)",
                  (int)sdecl->text_len, sdecl->text);
    }
    if (!m.failed && (mask & VELO_LANG_META_DERIVE_DFS) != 0 &&
        (mask & VELO_LANG_META_DERIVE_BFS) != 0) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, sdecl,
                  "'@derive[iter]' on '%.*s': 'dfs' and 'bfs' are opposite "
                  "walks — pick one ('dfs' is the default)",
                  (int)sdecl->text_len, sdecl->text);
    }
    if (!m.failed && (mask & VELO_LANG_META_DERIVE_PREORDER) != 0 &&
        (mask & VELO_LANG_META_DERIVE_POSTORDER) != 0) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, sdecl,
                  "'@derive[iter]' on '%.*s': 'preorder' and 'postorder' are "
                  "opposite orders — pick one ('preorder' is the default)",
                  (int)sdecl->text_len, sdecl->text);
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        *out = mask;
    }
    return VELO_SUCCESS;
}

/* The scheduling bands `@priority` accepts, by their velo spelling. This table
 * and the `TaskPriority` enum in the `velo` stdlib module are two spellings of
 * the ENGINE's velo_task_priority_t — the values here are that enum's symbols,
 * so this copy cannot drift from it, and a test
 * (test_meta_priority_names_match_the_engine) pins the stdlib's against both.
 *
 * Naming them in UPPERCASE matches the enum members a program writes at a spawn
 * site (`TaskPriority.HIGH`), so the decorator reads as the same vocabulary
 * without requiring the import a decorator has no other use for. */
static const struct {
    const char *name;
    velo_task_priority_t band;
} g_priority_bands[] = {
    {"CRITICAL", VELO_PRIORITY_CRITICAL},
    {"URGENT", VELO_PRIORITY_URGENT},
    {"HIGH", VELO_PRIORITY_HIGH},
    {"UTILITY", VELO_PRIORITY_UTILITY},
    {"NORMAL", VELO_PRIORITY_NORMAL},
    {"LOW", VELO_PRIORITY_LOW},
    {"BACKGROUND", VELO_PRIORITY_BACKGROUND},
    {"DEFERRED", VELO_PRIORITY_DEFERRED},
};
#define VELO_META_PRIORITY_BAND_COUNT                                          \
    (sizeof(g_priority_bands) / sizeof(g_priority_bands[0]))

size_t
velo_lang_meta_priority_band_count(void)
{
    return VELO_META_PRIORITY_BAND_COUNT;
}

const char *
velo_lang_meta_priority_band_name(size_t i, int *band)
{
    if (i >= VELO_META_PRIORITY_BAND_COUNT) {
        return NULL;
    }
    if (band != NULL) {
        *band = (int)g_priority_bands[i].band;
    }
    return g_priority_bands[i].name;
}

velo_error_code_t
velo_lang_meta_priority(const velo_ast_node_t *task, int *out,
                        velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = VELO_LANG_META_PRIORITY_NONE;
    }
    if (task == NULL || task->kind != VELO_AST_TASK_DECL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    int band = VELO_LANG_META_PRIORITY_NONE;
    for (size_t i = 0; i < task->metas.count && !m.failed; i++) {
        const velo_ast_node_t *meta = task->metas.items[i];
        if (!(meta->text_len == 8 && strncmp(meta->text, "priority", 8) == 0)) {
            continue; /* another attribute; its meaning is read elsewhere */
        }
        if (meta->items.count == 0) {
            /* REACHABLE — the table's arity check runs at the TAIL of the type
             * check while this reader runs earlier; see velo_lang_meta_align,
             * where the same assumption was a segfault. */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@priority' takes a band, like '@priority[HIGH]'");
            break;
        }
        const velo_ast_node_t *arg = meta->items.items[0];
        if (arg->kind != VELO_AST_IDENT) {
            /* Names the BARE form, because the likeliest way to land here is
             * writing the enum member a spawn site would take
             * (`@priority[TaskPriority.HIGH]`), which parses as a member
             * access. One vocabulary, two positions, and the decorator's is
             * unqualified: it decorates a declaration, and a declaration should
             * not need an import to annotate itself. */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                      "'@priority' takes a bare band name, like "
                      "'@priority[HIGH]'");
            break;
        }
        /* A FOUND flag, never a sentinel value: bands are SIGNED now
         * (types.h) and every 3-bit value names a real band — the old
         * `band = -1` sentinel became VELO_PRIORITY_UTILITY, silently
         * rejecting every above-NORMAL band through the `< 0` test
         * (measured: '@priority[HIGH]' refused with HIGH in the listed
         * set). The refusal message enumerates the TABLE rather than a
         * hardcoded list, so a band added there names itself here. */
        bool band_found = false;
        for (size_t k = 0; k < VELO_META_PRIORITY_BAND_COUNT; k++) {
            if (arg->text_len == strlen(g_priority_bands[k].name) &&
                strncmp(arg->text, g_priority_bands[k].name, arg->text_len) ==
                    0) {
                band = (int)g_priority_bands[k].band;
                band_found = true;
                break;
            }
        }
        if (!band_found) {
            char bands_buf[128];
            size_t off = 0;
            for (size_t k = 0;
                 k < VELO_META_PRIORITY_BAND_COUNT && off < sizeof bands_buf;
                 k++) {
                int w =
                    snprintf(bands_buf + off, sizeof bands_buf - off, "%s%s",
                             k == 0 ? "" : ", ", g_priority_bands[k].name);
                if (w < 0) {
                    break;
                }
                off += (size_t)w;
            }
            meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                      "'@priority' cannot use band '%.*s' — the bands are: "
                      "%s",
                      (int)arg->text_len, arg->text, bands_buf);
            break;
        }
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        *out = band;
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_meta_align(const velo_ast_node_t *sdecl, uint32_t *out,
                     velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        *out = 0;
    }
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    uint32_t align = 0;
    for (size_t i = 0; i < sdecl->metas.count && !m.failed; i++) {
        const velo_ast_node_t *meta = sdecl->metas.items[i];
        if (!(meta->text_len == 5 && strncmp(meta->text, "align", 5) == 0)) {
            continue; /* another attribute; its meaning is read elsewhere */
        }
        if (meta->items.count == 0) {
            /* REACHABLE, unlike the same shape in fire_action: the table's
             * arity check runs in velo_lang_meta_check, which the type check
             * runs at its TAIL — while this reader is called from the MAIN
             * pass (check_struct_fields). So a bare `@align` arrives here with
             * an empty item list, and indexing it is a segfault in the
             * compiler. Guarded, and reported the way the malformed-argument
             * case below is. */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@align' takes an alignment, like '@align[64]'");
            break;
        }
        const velo_ast_node_t *arg = meta->items.items[0];
        int64_t v = 0;
        if (arg->kind != VELO_AST_INT ||
            !velo_lang_parse_int_literal(arg->text, arg->text_len, &v)) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                      "'@align' takes an integer literal, like '@align[64]'");
            break;
        }
        if (v <= 0 || (v & (v - 1)) != 0) {
            /* C11 6.7.5p3: an alignment is a valid fundamental alignment,
             * which is a power of two. Say the rule, not just "invalid". */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                      "'@align' takes a positive power of two (1, 2, 4, 8, "
                      "…), got %lld",
                      (long long)v);
            break;
        }
        if (v > VELO_LANG_META_ALIGN_MAX) {
            /* A policy ceiling — nothing would FAIL on a wilder number, it
             * would just waste (see VELO_LANG_META_ALIGN_MAX). */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, arg,
                      "'@align' is capped at %d bytes (each instance is padded "
                      "up to it, in a task's arena and in the smaller region "
                      "arena a boundary copy uses), got %lld",
                      VELO_LANG_META_ALIGN_MAX, (long long)v);
            break;
        }
        align = (uint32_t)v;
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        *out = align;
    }
    return VELO_SUCCESS;
}

bool
velo_lang_meta_nocopy(const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL) {
        return false;
    }
    size_t n = strlen(VELO_LANG_META_NOCOPY);
    for (size_t i = 0; i < sdecl->metas.count; i++) {
        const velo_ast_node_t *meta = sdecl->metas.items[i];
        if (meta->text_len == n &&
            strncmp(meta->text, VELO_LANG_META_NOCOPY, n) == 0) {
            return true;
        }
    }
    return false;
}

/* The STRING value of @p meta's keyword @p key (length @p klen), or NULL when
 * the key is absent. The surface pass (check_kwarg) has already ensured a
 * present key's value is a string literal — the kind guard is belt-and-braces
 * for this public entry, which takes a bare AST. */
static const velo_ast_node_t *
extern_kwarg(const velo_ast_node_t *meta, const char *key, uint32_t klen)
{
    for (size_t i = 0; i < meta->items.count; i++) {
        const velo_ast_node_t *arg = meta->items.items[i];
        if (arg->kind == VELO_AST_KWARG && arg->text_len == klen &&
            strncmp(arg->text, key, klen) == 0 && arg->a != NULL &&
            arg->a->kind == VELO_AST_STRING) {
            return arg->a;
        }
    }
    return NULL;
}

/* The C backend writes an `@extern` key's CONTENT into the emitted C outside
 * any string literal (a symbol, a type, a header path), so each key's value is
 * held to the shape it names. The value is a plain `"..."` lexeme; a `"""`,
 * `r"..."` or escaped spelling has no C meaning and is refused. Stores the
 * content in @p *s / @p *n; false when the lexeme is not that shape. */
static bool
extern_value_content(const velo_ast_node_t *v, const char **s, size_t *n)
{
    if (v->text_len < 3 || v->text[0] != '"' || v->text[1] == '"' ||
        v->text[v->text_len - 1] != '"') {
        return false;
    }
    *s = v->text + 1;
    *n = v->text_len - 2;
    for (size_t i = 0; i < *n; i++) {
        unsigned char c = (unsigned char)(*s)[i];
        if (c < 0x20 || c >= 0x7f || c == '"' || c == '\\') {
            return false;
        }
    }
    return true;
}

/* Is @p v's content a C identifier (a function's symbol, `free=`,
 * `array_len=`), or with @p type_spelling a C type spelling built of
 * identifiers, spaces and `*` (`FILE *`, `const char **`)? */
static bool
extern_value_c_ok(const velo_ast_node_t *v, bool type_spelling)
{
    const char *s;
    size_t n;
    if (!extern_value_content(v, &s, &n)) {
        return false;
    }
    bool word = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ident = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '_';
        bool start = ident && !(c >= '0' && c <= '9');
        if (type_spelling ? !(ident || c == ' ' || c == '*')
                          : !(ident && (i > 0 || start))) {
            return false;
        }
        /* A word never starts with a digit in either shape. */
        if (ident && !word && !start) {
            return false;
        }
        word = ident;
    }
    return true;
}

/* `header=` is `"<path>"` or `"path"`: one `#include` line, so no quote,
 * backslash or control byte (a newline would end the directive and start a
 * new line of C), and an angle form closes once at its end. */
static bool
extern_header_ok(const velo_ast_node_t *v)
{
    const char *s;
    size_t n;
    if (!extern_value_content(v, &s, &n)) {
        return false;
    }
    if (s[0] != '<') {
        return memchr(s, '<', n) == NULL && memchr(s, '>', n) == NULL;
    }
    return n >= 3 && s[n - 1] == '>' && memchr(s + 1, '<', n - 2) == NULL &&
           memchr(s + 1, '>', n - 2) == NULL;
}

/* The module's `@abi` attribute node, or NULL when it carries none. A PROGRAM
 * node's `metas` are the module's own (ast.h) — on a merged program, the MAIN
 * module's, which is the only copy that can mean anything (see the g_attrs
 * row). */
static const velo_ast_node_t *
abi_meta_of(const velo_ast_node_t *program)
{
    if (program == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < program->metas.count; i++) {
        const velo_ast_node_t *meta = program->metas.items[i];
        if (meta->text_len == strlen("abi") &&
            strncmp(meta->text, "abi", meta->text_len) == 0) {
            return meta;
        }
    }
    return NULL;
}

/* `@abi`'s MEANING pass: the key it requires, and what the value may be.
 *
 * Runs in the CHECKER, so both backends refuse the same programs even though
 * only the C backend consumes the value — a `@abi[prefix="velo"]` that the VM
 * accepted and the C backend rejected would be exactly the backend divergence
 * the shared checker exists to prevent. The VM validates and then ignores it;
 * nothing in the VM reads a C symbol name. */
static void
check_module_abi(meta_t *m, const velo_ast_node_t *program)
{
    const velo_ast_node_t *meta = abi_meta_of(program);
    if (meta == NULL) {
        return;
    }
    const velo_ast_node_t *v = extern_kwarg(meta, "prefix", 6);
    if (v == NULL) {
        /* A bare `@abi` configures nothing. Refused rather than ignored: the
         * attribute's whole effect is its keys, so a silent no-op here is a
         * user watching the default prefix come out of a file that asked for
         * another one. */
        meta_fail(m, VELO_ERROR_LANG_TYPE, meta,
                  "'@abi' requires prefix=\"...\" (the C symbol prefix this "
                  "unit's emitted names carry)");
        return;
    }
    /* text_len counts the surrounding quotes, exactly as @extern's own
     * empty-value check reads it. */
    const char *s = v->text + 1;
    uint32_t len = v->text_len >= 2 ? v->text_len - 2 : 0;
    const char *why = velo_mangle_user_prefix_reason(s, len);
    if (why != NULL) {
        /* Raised at the VALUE node, not the attribute: the surface pass sets
         * the precedent (a wrong literal kind reports at the arg), and the
         * caret should land on the string the author has to change. */
        meta_fail(m, VELO_ERROR_LANG_TYPE, v, "'@abi' prefix %s (got \"%.*s\")",
                  why, (int)len, s);
    }
}

const char *
velo_lang_meta_abi_prefix(const velo_ast_node_t *program, uint32_t *out_len)
{
    if (out_len != NULL) {
        *out_len = 0;
    }
    const velo_ast_node_t *meta = abi_meta_of(program);
    if (meta == NULL) {
        return NULL;
    }
    const velo_ast_node_t *v = extern_kwarg(meta, "prefix", 6);
    /* A missing or empty value cannot reach a caller that ran the checker
     * (check_module_abi refuses both). Answering "no prefix" rather than
     * asserting keeps this public entry safe on a bare AST, where the honest
     * answer is the default. */
    if (v == NULL || v->text_len <= 2) {
        return NULL;
    }
    if (out_len != NULL) {
        *out_len = v->text_len - 2;
    }
    return v->text + 1;
}

/* The INTEGER-literal value node of @p meta's keyword @p key, or NULL when
 * absent. Mirror of extern_kwarg for the int-valued keys (ticks=); the
 * kind guard is the same belt for this public entry's bare-AST callers. */
static const velo_ast_node_t *
extern_int_kwarg(const velo_ast_node_t *meta, const char *key, uint32_t klen)
{
    for (size_t i = 0; i < meta->items.count; i++) {
        const velo_ast_node_t *arg = meta->items.items[i];
        if (arg->kind == VELO_AST_KWARG && arg->text_len == klen &&
            strncmp(arg->text, key, klen) == 0 && arg->a != NULL &&
            arg->a->kind == VELO_AST_INT) {
            return arg->a;
        }
    }
    return NULL;
}

bool
velo_lang_meta_is_module_task(const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return false;
    }
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 11 && strncmp(m->text, "module_task", 11) == 0) {
            return true;
        }
    }
    return false;
}

/* The registry index a `@native` declaration binds to, or -1 if @p decl has no
 * `@native` (or it is malformed). ONE COPY, read by the checker (to validate
 * the declaration), by the VM compiler (to emit VELO_OP_CALL_NATIVE) and by
 * the C backend (to emit the row's cname) — the three sites that would
 * otherwise each re-derive the same binding and drift. */
bool
velo_lang_meta_is_native(const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return false;
    }
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 6 && strncmp(m->text, "native", 6) == 0) {
            return true;
        }
    }
    return false;
}

/* The surface rules of an `@facts` decorator (its keys and literal kinds), for
 * velo_lang_meta_facts in meta_test_facts.c. */
bool
meta_check_facts_args(meta_t *m, const velo_ast_node_t *at)
{
    return check_args(m, at, attr_lookup("facts", 5));
}

/* PRESENCE of `@export`, spelled the `velo_lang_meta_is_native` way and for
 * the same one-copy reason: the CHECKER validates the exported signature
 * through it, the `--emit-lib` GATE decides exportability through it, and the
 * EMITTER writes the wrapper and the header declaration through it. Three
 * readers on one fact — a fourth spelling is how a header would come to
 * declare a function the TU never defines. */
bool
velo_lang_meta_is_export(const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return false;
    }
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 6 && strncmp(m->text, "export", 6) == 0) {
            return true;
        }
    }
    return false;
}

int
velo_lang_meta_native_index(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL) {
        return -1;
    }
    const velo_ast_node_t *meta = NULL;
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 6 && strncmp(m->text, "native", 6) == 0) {
            meta = m;
            break;
        }
    }
    if (meta == NULL) {
        return -1;
    }
    const velo_ast_node_t *mod = extern_kwarg(meta, "module", 6);
    const velo_ast_node_t *nm = extern_kwarg(meta, "name", 4);
    if (mod == NULL || mod->text == NULL) {
        return -1; /* module= is required; the checker reports it */
    }
    /* The lexeme still carries its quotes. */
    char modbuf[32];
    uint32_t mlen = mod->text_len;
    const char *mtext = mod->text;
    if (mlen >= 2 && (mtext[0] == '"' || mtext[0] == '\'')) {
        mtext++;
        mlen -= 2;
    }
    if (mlen == 0 || mlen >= sizeof modbuf) {
        return -1;
    }
    memcpy(modbuf, mtext, mlen);
    modbuf[mlen] = '\0';

    const char *ntext = decl->text; /* defaults to the declaration's name */
    uint32_t nlen = decl->text_len;
    if (nm != NULL && nm->text != NULL) {
        ntext = nm->text;
        nlen = nm->text_len;
        if (nlen >= 2 && (ntext[0] == '"' || ntext[0] == '\'')) {
            ntext++;
            nlen -= 2;
        }
    }
    if (ntext == NULL || nlen == 0) {
        return -1;
    }
    return velo_lang_native_find_in_module(modbuf, ntext, nlen);
}

/* The BOOLEAN value of @p meta's keyword @p key (length @p klen), or false when
 * the key is absent. check_kwarg has already ensured a present bool key's value
 * is a True/False literal. */
static bool
extern_bool_kwarg(const velo_ast_node_t *meta, const char *key, uint32_t klen)
{
    for (size_t i = 0; i < meta->items.count; i++) {
        const velo_ast_node_t *arg = meta->items.items[i];
        if (arg->kind == VELO_AST_KWARG && arg->text_len == klen &&
            strncmp(arg->text, key, klen) == 0 && arg->a != NULL &&
            arg->a->kind == VELO_AST_BOOL) {
            return arg->a->flag;
        }
    }
    return false;
}

bool
velo_lang_meta_is_coroutine_extern(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b != NULL) {
        return false;
    }
    velo_lang_meta_extern_t ext;
    return velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
           ext.coroutine;
}

bool
velo_lang_meta_is_contained_extern(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b != NULL) {
        return false;
    }
    velo_lang_meta_extern_t ext;
    return velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
           ext.contained;
}

bool
velo_lang_meta_is_borrowing_extern(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b != NULL) {
        return false;
    }
    velo_lang_meta_extern_t ext;
    return velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
           ext.borrows;
}

bool
velo_lang_extern_struct_is_view(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_STRUCT_DECL ||
        decl->items.count == 0) {
        return false;
    }
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(decl, &ext, NULL) != VELO_SUCCESS) {
        return false;
    }
    /* The name slice is quote-included (`"GError *"`): the char before the
     * closing quote — past any trailing spaces — decides. */
    uint32_t i = ext.name_len;
    if (i < 3) { /* shortest starred name is `"*"` */
        return false;
    }
    i -= 2; /* skip the closing quote */
    while (i > 0 && ext.name[i] == ' ') {
        i--;
    }
    return ext.name[i] == '*';
}

velo_lang_extern_runtime_t
velo_lang_meta_extern_runtime(const velo_ast_node_t *decl)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL || decl->b != NULL) {
        return VELO_LANG_EXTERN_RT_INLINE;
    }
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(decl, &ext, NULL) != VELO_SUCCESS) {
        return VELO_LANG_EXTERN_RT_INLINE;
    }
    return ext.runtime;
}

velo_error_code_t
velo_lang_meta_extern(const velo_ast_node_t *decl, velo_lang_meta_extern_t *out,
                      velo_lang_eval_diag_t *diag)
{
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (decl == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    const velo_ast_node_t *meta = NULL;
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 6 && strncmp(m->text, "extern", 6) == 0) {
            meta = m;
            break;
        }
    }
    if (meta == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT; /* caller misuse: not extern */
    }
    bool is_struct = decl->kind == VELO_AST_STRUCT_DECL;
    const velo_ast_node_t *h = extern_kwarg(meta, "header", 6);
    const velo_ast_node_t *n = extern_kwarg(meta, "name", 4);
    const velo_ast_node_t *l = extern_kwarg(meta, "lib", 3);
    const velo_ast_node_t *mod = extern_kwarg(meta, "module", 6);
    const velo_ast_node_t *rt = extern_kwarg(meta, "runtime", 7);
    const velo_ast_node_t *tk = extern_int_kwarg(meta, "ticks", 5);
    const velo_ast_node_t *fr = extern_kwarg(meta, "free", 4);
    const velo_ast_node_t *ec = extern_kwarg(meta, "emit_cast", 9);
    const velo_ast_node_t *al = extern_kwarg(meta, "array_len", 9);
    bool coroutine = extern_bool_kwarg(meta, "coroutine", 9);
    bool borrows = extern_bool_kwarg(meta, "borrows", 7);
    bool contained = extern_bool_kwarg(meta, "contained", 9);
    velo_lang_extern_runtime_t runtime = VELO_LANG_EXTERN_RT_INLINE;
    int64_t ticks = 0;
    meta_t m = {0};
    if (contained && (is_struct || coroutine)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' contained=True is for a C function, not a "
                  "struct or a coroutine");
    }
    if (coroutine) {
        /* A coroutine extern is a spawn-service MODULE task: it binds to a
         * registered module (module= + name=), not a dlsym'd C symbol, so it
         * takes no header=/lib=. A struct cannot be a coroutine. */
        if (is_struct) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' coroutine=True is for a task, not a struct");
        } else if (mod == NULL) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' requires module=\"...\" (the "
                      "registered module its task lives in)");
        } else if (n == NULL) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' requires name=\"...\" (the "
                      "module's task entry)");
        } else if (h != NULL || l != NULL) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' takes no header= / lib= (it is a "
                      "module task, spawned by name, not a C symbol)");
        } else if (mod->text_len <= 2 || n->text_len <= 2) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' keys (module / name) must not be empty");
        }
    } else if (mod != NULL) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' module= requires coroutine=True; a blocking "
                  "'@extern' binds a C symbol via header= / lib=");
    } else if (h == NULL) {
        meta_fail(
            &m, VELO_ERROR_LANG_TYPE, meta,
            "'@extern' requires header=\"...\" (the C header to include)");
    } else if (n == NULL) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' requires name=\"...\" (the C symbol's name)");
    } else if (is_struct && l != NULL) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "an '@extern' struct is an opaque handle to a C type and "
                  "takes no lib=; a library is dlopen'd only for a function");
        /* lib= is OPTIONAL on a function. Present, it names the external shared
         * library the VM dlopens ("m", "c", or a path). ABSENT, the symbol is
         * one already in the HOST process — the running executable and what it
         * links — resolved by the VM against dlopen(NULL) and by the C backend
         * as a plain direct call linked against the same runtime. This is how
         * the stdlib binds velo's own `velo_*` C (e.g. `regex`), the way a
         * plugin resolves `velo_*` from the host; the C backend never had a lib
         * concept to begin with. */
    } else if (h->text_len <= 2 || n->text_len <= 2 ||
               (l != NULL && l->text_len <= 2)) {
        /* An empty value (`""`) would emit `#include ""` or an empty C symbol —
         * a mystifying downstream error. Reject it here. (text_len counts the
         * surrounding quotes, so <= 2 is an empty content.) */
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' keys (header / name / lib) must not be empty");
    }
    /* The runtime declarations. The illegal set,
     * explicit (docs/scheduler-scale.md): a value outside
     * {complex, noreturn}; ticks COMBINED with runtime= (a declared
     * constant cost contradicts "long-running"); a non-positive ticks.
     * Plus the position fences: both keys describe a FUNCTION call's
     * dispatch/cost, so a struct rejects them, and a coroutine (spawned
     * as a module task, never dispatched as a call) rejects them too —
     * a silently ignored declaration would be worse than a fence. */
    /* borrows=True is a fact about a C CALL's arguments: a struct has none,
     * and a coroutine's are copied into the module task it spawns. */
    if (!m.failed && borrows && (is_struct || coroutine)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' borrows=True is for a C function, not a %s",
                  is_struct ? "struct" : "coroutine");
    }
    if (!m.failed && (rt != NULL || tk != NULL)) {
        if (is_struct) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' %s is for a function (a call's dispatch "
                      "class / cost), not a struct",
                      rt != NULL ? "runtime=" : "ticks=");
        } else if (coroutine) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' takes no %s (it is spawned as "
                      "a module task, never dispatched as a call)",
                      rt != NULL ? "runtime=" : "ticks=");
        } else if (rt != NULL && tk != NULL) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' ticks= cannot combine with runtime=: a "
                      "declared constant cost contradicts a long-running "
                      "runtime — declare one or the other");
        }
    }
    if (!m.failed && rt != NULL) {
        /* rt is the quote-included string-literal value node. */
        const char *v = rt->text + 1;
        uint32_t vlen = rt->text_len >= 2 ? rt->text_len - 2 : 0;
        if (vlen == 7 && strncmp(v, "complex", 7) == 0) {
            runtime = VELO_LANG_EXTERN_RT_COMPLEX;
        } else if (vlen == 8 && strncmp(v, "noreturn", 8) == 0) {
            runtime = VELO_LANG_EXTERN_RT_NORETURN;
        } else {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, rt,
                      "'@extern' runtime= is \"complex\" (long-running: "
                      "dispatched to a dedicated scheduler) or \"noreturn\" "
                      "(a mainloop runner), not %.*s",
                      (int)rt->text_len, rt->text);
        }
    }
    if (!m.failed && tk != NULL) {
        if (!velo_lang_parse_int_literal(tk->text, tk->text_len, &ticks)) {
            /* Distinct from the sign rule: the parser returns false on
             * ERANGE, and "takes a positive cost bound" would name the
             * wrong problem for an overflowing literal. */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, tk,
                      "'@extern' ticks= does not fit a 64-bit int");
        } else if (ticks <= 0) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, tk,
                      "'@extern' ticks= takes a positive cost bound "
                      "(a ~constant-time declaration, not for O(n)-or-worse "
                      "functions)");
        }
    }
    if (!m.failed && fr != NULL) {
        /* free= (T-CAP a): the C function that releases a TRANSFER-FULL
         * result after the wrapper's copy. A struct has no call and a
         * coroutine no C result; whether the RETURN TYPE warrants it
         * (str only, v1) needs the signature — the checker's half,
         * like @typeof's. */
        if (is_struct) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' free= is for a function (the symbol that "
                      "releases its transfer-full result), not a struct");
        } else if (coroutine) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' takes no free= (it returns "
                      "nothing to release)");
        }
    }
    if (!m.failed && ec != NULL) {
        /* emit_cast= (GI 7b): the C callback slot's type name, applied to
         * the Emit stub. Struct/coroutine refusal is THIS pass's, like
         * free='s split (the requires-an-Emit-parameter half needs the
         * signature and is the checker's). BEFORE the diag copy-out —
         * the first placement sat after it and was worse than inert: it
         * returned an error with a ZEROED diag, and the checker's
         * `tc_fail(tc, de.error, …)` then latched failed with error 0,
         * which the epilogue mapped back to SUCCESS — one key typo
         * switched the whole type check off for the rest of the file
         * (review Blocker, probe-measured). */
        if (is_struct) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' emit_cast= names the C callback slot's "
                      "type for a FUNCTION's Emit parameter, not a struct");
        } else if (coroutine) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' takes no emit_cast= (it has "
                      "no C callback slot)");
        } else if (ec->text_len <= 2) {
            /* The one optional key whose EMPTY value is fatal downstream
             * (`() stub` is not C) — the same must-not-be-empty fence
             * header=/name=/lib= carry, for the same mystifying-error
             * reason (review Should-fix). */
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' emit_cast= must not be empty");
        }
    }
    if (!m.failed && al != NULL) {
        /* array_len= (T-CAP c): names the C function's length parameter
         * coupled to this binding's ONE counted `List[u8]` parameter —
         * the position fences mirror free=/emit_cast= (a function's
         * signature property; a struct has no call and a coroutine no
         * C parameter list of its own). Whether the signature actually
         * carries the required List[u8] parameter — and only one —
         * needs the whole signature and is the checker's half (like
         * free='s return-type half). */
        if (is_struct) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' array_len= is for a function (it names the "
                      "length parameter coupled to a counted array "
                      "argument), not a struct");
        } else if (coroutine) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "a coroutine '@extern' takes no array_len= (it has no "
                      "C parameter list of its own)");
        } else if (al->text_len <= 2) {
            meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                      "'@extern' array_len= must not be empty");
        }
    }
    /* Each key's content is written into the emitted C as the C text it
     * names (extern_value_c_ok, extern_header_ok), so it may be nothing
     * else. */
    if (!m.failed && n != NULL && !extern_value_c_ok(n, is_struct)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  is_struct ? "'@extern' name= of a struct must be a C type "
                              "spelling: identifiers, spaces and '*'"
                            : "'@extern' name= must be a C identifier");
    }
    if (!m.failed && h != NULL && !extern_header_ok(h)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' header= must be \"<path>\" or \"path\" with no "
                  "quote, backslash or control character in the path");
    }
    if (!m.failed && mod != NULL && !extern_value_c_ok(mod, false)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' module= must be a C identifier");
    }
    if (!m.failed && fr != NULL && !extern_value_c_ok(fr, false)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' free= must be a C identifier");
    }
    if (!m.failed && al != NULL && !extern_value_c_ok(al, false)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' array_len= must be a C identifier");
    }
    if (!m.failed && ec != NULL && !extern_value_c_ok(ec, true)) {
        meta_fail(&m, VELO_ERROR_LANG_TYPE, meta,
                  "'@extern' emit_cast= must be a C type spelling: "
                  "identifiers, spaces and '*'");
    }
    if (m.failed) {
        if (diag != NULL) {
            diag->error = m.error;
            diag->line = m.line;
            diag->col = m.col;
            snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
        }
        return m.error;
    }
    if (out != NULL) {
        out->runtime = runtime;
        out->ticks = ticks;
        if (fr != NULL) {
            out->free_fn = fr->text;
            out->free_fn_len = fr->text_len;
        }
        if (ec != NULL) {
            out->emit_cast = ec->text;
            out->emit_cast_len = ec->text_len;
        }
        if (al != NULL) {
            out->array_len = al->text;
            out->array_len_len = al->text_len;
        }
        out->coroutine = coroutine;
        out->borrows = borrows;
        out->contained = contained;
        /* Reaching here means the required-key branches did not fire (they set
         * m.failed, a correlation the analyzer cannot see) — so n is present in
         * both modes, and module (coroutine) / header (blocking) with it. */
        assert(n != NULL);
        out->name = n->text;
        out->name_len = n->text_len;
        if (coroutine) {
            assert(mod != NULL);
            out->module = mod->text;
            out->module_len = mod->text_len;
        } else {
            assert(h != NULL);
            out->header = h->text;
            out->header_len = h->text_len;
            if (l != NULL) {
                out->lib = l->text;
                out->lib_len = l->text_len;
            }
        }
    }
    return VELO_SUCCESS;
}

/* Fire one validated ACTION: report its message, verbatim, at the line it is
 * written on, in the file @p path (NULL = the file being compiled).
 *
 * An ERROR is NOT added to the diagnostic list here — it is raised on the
 * sticky `meta_t` channel and reported by the caller, which is what already
 * knows how to attribute an error to its file (the loader composes the path in;
 * the type checker's tail mirrors it into the list). Adding it here as well
 * would print it twice. */
static void
fire_action(meta_t *m, const velo_ast_node_t *act, const meta_attr_t *attr,
            const char *path)
{
    if (attr->checked) {
        /* A CHECKED action's meaning needs the type environment — the type
         * checker's own pass evaluates it. This pass only validated it. */
        return;
    }
    if (act->items.count == 0) {
        /* Unreachable: every diagnostic action's row demands its message
         * (min_args == 1) and check_args has run. Guarded because the
         * alternative is indexing an empty list — a table row and the code that
         * acts on it drifting apart is exactly the bug class this costs one
         * branch to rule out. */
        meta_fail(m, VELO_ERROR_LANG_TYPE, act, "'@%s' takes a message",
                  attr->name);
        return;
    }
    const velo_ast_node_t *arg = act->items.items[0]; /* checked: a string */
    char *msg = NULL;
    size_t len = 0;
    if (!velo_lang_string_unescape(arg->text, arg->text_len, &msg, &len)) {
        meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, act, "out of memory");
        return;
    }
    if (attr->severity == VELO_LANG_SEVERITY_ERROR) {
        meta_fail(m, VELO_ERROR_LANG_TYPE, act, "%s", msg);
    } else if (!velo_lang_diag_add_in(m->diags, path, attr->severity,
                                      VELO_ERROR_LANG_TYPE, act->line, act->col,
                                      "%s", msg)) {
        meta_fail(m, VELO_ERROR_OUT_OF_MEMORY, act, "out of memory");
    }
    free(msg);
}

velo_error_code_t
velo_lang_meta_actions(const velo_ast_node_t *program, const char *path,
                       velo_lang_diag_list_t *diags,
                       velo_lang_eval_diag_t *diag)
{
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {.diags = diags};
    /* In source order: an action's position is its whole semantics — it fires
     * where it is written, so the first `@compile_error` in the file is the one
     * the author reads. */
    for (size_t i = 0; i < program->actions.count && !m.failed; i++) {
        const velo_ast_node_t *act = program->actions.items[i];
        /* The table decides what may stand here: `@compile_error(…)` fires, but
         * `@typeof(x)` is a compile-time EXPRESSION and standing alone it says
         * nothing — check_attr rejects it, naming where it does belong. */
        const meta_attr_t *attr = check_attr(&m, act, META_POS_TOPLEVEL);
        if (attr == NULL) {
            break;
        }
        fire_action(&m, act, attr, path);
    }
    if (m.failed && diag != NULL) {
        diag->error = m.error;
        diag->line = m.line;
        diag->col = m.col;
        snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
    }
    return m.failed ? m.error : VELO_SUCCESS;
}

bool
velo_lang_meta_attr_known(const char *name, uint32_t len)
{
    return attr_lookup(name, len) != NULL;
}

bool
velo_lang_meta_expr(const velo_ast_node_t *meta, velo_lang_meta_expr_t *out,
                    velo_lang_eval_diag_t *diag)
{
    if (meta == NULL || meta->kind != VELO_AST_META || out == NULL) {
        return false;
    }
    meta_t m = {0};
    const meta_attr_t *attr = check_attr(&m, meta, META_POS_EXPR);
    if (attr != NULL) {
        /* The table admitted it here, so it is one of these — and which one it
         * is is a name lookup, not a guess. */
        if (strcmp(attr->name, "typeof") == 0) {
            *out = VELO_LANG_META_EXPR_TYPEOF;
        } else if (strcmp(attr->name, "typename") == 0) {
            *out = VELO_LANG_META_EXPR_TYPENAME;
        } else if (strcmp(attr->name, "has_field") == 0) {
            *out = VELO_LANG_META_EXPR_HAS_FIELD;
        } else if (strcmp(attr->name, "has_method") == 0) {
            *out = VELO_LANG_META_EXPR_HAS_METHOD;
        } else if (strcmp(attr->name, "field_type") == 0) {
            *out = VELO_LANG_META_EXPR_FIELD_TYPE;
        } else if (strcmp(attr->name, "field") == 0) {
            *out = VELO_LANG_META_EXPR_FIELD;
        } else if (strcmp(attr->name, "sizeof") == 0) {
            *out = VELO_LANG_META_EXPR_SIZEOF;
        } else if (strcmp(attr->name, "is_function") == 0) {
            *out = VELO_LANG_META_EXPR_IS_FUNCTION;
        } else if (strcmp(attr->name, "has_signature") == 0) {
            *out = VELO_LANG_META_EXPR_HAS_SIGNATURE;
        } else if (strcmp(attr->name, "return_type") == 0) {
            *out = VELO_LANG_META_EXPR_RETURN_TYPE;
        } else if (strcmp(attr->name, "parameter_types") == 0) {
            *out = VELO_LANG_META_EXPR_PARAMETER_TYPES;
        } else if (strcmp(attr->name, "fields") == 0) {
            *out = VELO_LANG_META_EXPR_FIELDS;
        } else if (strcmp(attr->name, "param") == 0) {
            *out = VELO_LANG_META_EXPR_PARAM;
        } else {
            /* EXPLICIT, not a catch-all: a final
             * `else { *out = FIELDS; }` would quietly make every attribute
             * added after it behave as `@fields` — a new expression form would
             * be mis-dispatched with no diagnostic anywhere. */
            if (diag != NULL) {
                diag->error = VELO_ERROR_LANG_TYPE;
                snprintf(diag->msg, sizeof(diag->msg),
                         "'@%s' is not a compile-time expression", attr->name);
            }
            return false;
        }
        return true;
    }
    if (diag != NULL) {
        diag->error = m.error;
        diag->line = m.line;
        diag->col = m.col;
        snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
    }
    return false;
}

velo_error_code_t
velo_lang_meta_check(const velo_ast_node_t *program,
                     velo_lang_diag_list_t *diags, velo_lang_eval_diag_t *diag,
                     uint16_t *fail_mod)
{
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {.diags = diags};

    /* Pass 0: the MODULE's own attributes (those above its docstring). On a
     * merged program these are the MAIN module's — an imported module's are
     * validated by the loader, the only thing that sees each file's own program
     * node (the merge keeps the declarations, not the modules). */
    uint32_t mdep_len = 0;
    const char *mdep = NULL;
    if (check_metas(&m, program, true)) {
        /* The value half of the module's attributes, after the surface half
         * passed. `@abi`'s is here rather than lazily at its consumer so a bad
         * prefix is a compile error on BOTH backends — the VM never emits a C
         * name and would otherwise accept what the C backend refuses. */
        check_module_abi(&m, program);
        /* Running a deprecated module is a use of it, so say so — once, at the
         * top of the file. (An IMPORT of one is warned about by the loader, at
         * the import site.) The rendered diagnostic already names the file, so
         * the message does not repeat it. */
        mdep = velo_lang_meta_deprecated(program, &mdep_len);
        if (mdep != NULL &&
            !diag_module_deprecated(m.diags, NULL, 0, NULL, program->line,
                                    program->col, mdep, mdep_len)) {
            meta_fail(&m, VELO_ERROR_OUT_OF_MEMORY, program, "out of memory");
        }
    }

    /* Pass 1: validate every task's attributes and collect the deprecations.
     * Struct methods cannot carry one yet — the parser rejects an attribute
     * anywhere but above a task — so only the top-level task decls are
     * visited. */
    for (size_t i = 0; i < program->items.count && !m.failed; i++) {
        const velo_ast_node_t *decl = program->items.items[i];
        if (decl->kind == VELO_AST_TASK_DECL) {
            m.mod = decl->mod_id;
            apply_metas(&m, decl);
        }
    }
    m.mod = 0; /* pass 2's only failure is out of memory: the main module's */

    /* Pass 2: warn at the use sites. Skipped entirely when the program
     * deprecates nothing, which is the common case. */
    for (size_t i = 0; !m.failed && m.ndeps > 0 && i < program->items.count;
         i++) {
        const velo_ast_node_t *decl = program->items.items[i];
        if (decl->kind == VELO_AST_TASK_DECL) {
            if (!in_deprecated_code(&m, decl, mdep)) {
                warn_uses(&m, decl->b); /* the body */
                /* …and a task's PARAMS, whose `b` is a default-value expression
                 * — `task f(x: int = old())` is a call site like any other,
                 * just one that is not in the body. */
                for (size_t k = 0; k < decl->items.count && !m.failed; k++) {
                    warn_uses(&m, decl->items.items[k]->b);
                }
            }
        } else if ((decl->kind == VELO_AST_STRUCT_DECL ||
                    decl->kind == VELO_AST_ENUM_DECL) &&
                   decl->b != NULL) {
            /* An enum method is a TASK_DECL in decl->b exactly
             * like a struct's, so a deprecated-name reference inside one
             * warns identically. */
            for (size_t k = 0; k < decl->b->items.count && !m.failed; k++) {
                const velo_ast_node_t *method = decl->b->items.items[k];
                if (!in_deprecated_code(&m, method, mdep)) {
                    warn_uses(&m, method->b);
                }
            }
        }
    }

    velo_error_code_t rc = m.failed ? m.error : VELO_SUCCESS;
    if (fail_mod != NULL) {
        *fail_mod = m.failed ? m.fail_mod : 0;
    }
    if (m.failed && diag != NULL) {
        diag->error = m.error;
        diag->line = m.line;
        diag->col = m.col;
        snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
    }
    for (size_t i = 0; i < m.ndeps; i++) {
        free(m.deps[i].msg);
    }
    free(m.deps);
    return rc;
}

velo_error_code_t
velo_lang_meta_check_module(const velo_ast_node_t *program,
                            velo_lang_eval_diag_t *diag)
{
    if (program == NULL || program->kind != VELO_AST_PROGRAM) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    meta_t m = {0};
    if (check_metas(&m, program, true)) {
        /* Per FILE, so an imported module's own `@abi` value is validated too
         * — loader.c then refuses its POSITION separately (an imported
         * module's copy is dead, since the merge keeps declarations and not
         * modules). Surface, then value, then placement. */
        check_module_abi(&m, program);
    }
    if (m.failed && diag != NULL) {
        diag->error = m.error;
        diag->line = m.line;
        diag->col = m.col;
        snprintf(diag->msg, sizeof(diag->msg), "%s", m.msg);
    }
    return m.failed ? m.error : VELO_SUCCESS;
}

bool
velo_lang_meta_warn_module_use(const velo_ast_node_t *module, const char *name,
                               uint32_t name_len, const char *in_path,
                               uint32_t line, uint32_t col,
                               velo_lang_diag_list_t *diags)
{
    uint32_t dep_len = 0;
    const char *dep = velo_lang_meta_deprecated(module, &dep_len);
    if (dep == NULL) {
        return true; /* not deprecated: nothing to say */
    }
    return diag_module_deprecated(diags, name, name_len, in_path, line, col,
                                  dep, dep_len);
}

bool
velo_lang_meta_program_spawns(const velo_ast_node_t *program)
{
    static const char start[] = "\"velo_subprocess_start\"";
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *decl = program->items.items[i];
        if (decl->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        /* The module's own `@native` row, or a program's `@extern` of the
         * same C function: either starts a child. */
        int idx = velo_lang_meta_native_index(decl);
        const velo_lang_native_t *row =
            idx >= 0 ? velo_lang_native_at(idx) : NULL;
        if (row != NULL && row->cname != NULL &&
            strcmp(row->cname, "velo_subprocess_start") == 0) {
            return true;
        }
        velo_lang_meta_extern_t ext;
        if (velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
            ext.name_len == sizeof(start) - 1 &&
            memcmp(ext.name, start, sizeof(start) - 1) == 0) {
            return true;
        }
    }
    return false;
}
