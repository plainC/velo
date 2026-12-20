/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_types.c
 * @brief C backend, native types: generic substitution, struct instantiation
 * and mangling.
 *
 * Split out of codegen.c; see that file's header for the family. The active
 * generic substitution (g_tsubst and its tsubst_bind / tsubst_restore seam),
 * match-arm deadness, struct instantiation and the instantiation-suffix
 * mangling. Its siblings: codegen_types_ctype.c (native type emission, task
 * return and parameter ctypes, binding ctypes, int wraps),
 * codegen_types_closure.c (function values, lambdas and closures) and
 * codegen_types_frame.c (local representation and the frame identifier
 * tables); what they call across is declared in codegen_types_internal.h.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/arena.h" /* velo_arena_alloc (the frame memo) */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/extern_ffi.h" /* fixed-width field classification */
#include "velo/lang/mangle.h"     /* the joint every minted name is built on */
#include "velo/lang/token.h"      /* VELO_TOK_KW_ERROR (cg_eu_value_role) */
#include "velo/lang/type.h"

/* ---- Native-int backend -------------------------------------------------- *
 * When every task in the program is statically typed over `int` alone, it is
 * lowered to plain C over `int64_t` — native operators, direct returns, no
 * boxed velo_lang_value_t and no Velo runtime dependency (only <stdint.h>).
 * This is the "looks hand-written" path the static typing makes possible.
 * Scope: int params/locals/return; `+ - *` and comparisons; `- ` (unary minus);
 * if/elif/ else; while; `for x in range(...)` with a positive literal step;
 * let/assign/
 * `+=`/`-=`; return; and calls to other native tasks. Anything else (division,
 * `**`, bitwise, and/or/not, any compound value, a struct, a non-int type,
 * suspension) disqualifies the whole program, which then uses the boxed path.
 */

/* Type-parameter arity bound — post-excision (2026-08-18) it sizes only the
 * STRUCT side's substitution arrays (struct_inst_subst and the
 * collect_struct_insts family); the task-side users died with the dead
 * generic family. */
#define VELO_CG_MAX_TPARAMS 8
static const struct tsubst_entry *g_tsubst;
/* Holds tsubst_deep's copies: a bind's target outlives the query that built it
 * (a tuple shape, a nested bind). */
static velo_arena_t g_tsubst_arena;
static bool g_tsubst_arena_live;
static int g_tsubst_n;

/* THE ONE BIND/RESTORE SEAM for the active generic substitution. A file
 * global rather than a cg_t field or a threaded parameter, deliberately:
 * the resolvers in the chain take no cg at all (tsubst_resolve,
 * ctype_of_type) or a mutable cg reached only from const-cg gate callers
 * (mangle_ctype_walk), so threading would de-const or re-sign ~150 direct
 * call sites plus every transitive caller of each; the same
 * measured trade recorded at g_cg_decline_decl (codegen.c). What that choice
 * COSTS is the evaluation-context trap the spawn-graph slice hit: a
 * BUILD-ONCE whole-program precompute runs UNBOUND where the per-query
 * walks it replaced ran under each instantiation's binding. Two mitigations
 * live here instead of a type system: every binding scope goes through
 * tsubst_bind/tsubst_restore (one greppable spelling, no hand-rolled
 * save/restore to drift), and a build-once seam calls
 * tsubst_assert_unbound() so the "runs unbound" doc sentence is an
 * executable invariant, not prose. struct tsubst_entry and tsubst_saved_t
 * are declared in codegen_types_internal.h (beside VELO_CG_MAX_INSTS) since
 * codegen_struct*.c's struct emitters also need the complete
 * types. */
tsubst_saved_t
tsubst_bind(const struct tsubst_entry *sub, int n)
{
    tsubst_saved_t saved;
    saved.sub = g_tsubst;
    saved.n = g_tsubst_n;
    g_tsubst = n > 0 ? sub : NULL; /* zero entries resolve nothing */
    g_tsubst_n = n;
    return saved;
}

void
tsubst_restore(tsubst_saved_t saved)
{
    g_tsubst = saved.sub;
    g_tsubst_n = saved.n;
}

/* Call at the entry of a BUILD-ONCE whole-program precompute (the spawn
 * graph, the feature-latch block): its results are computed once and read
 * under every later binding, so it must observe types UNBOUND — a term
 * that resolves differently per instantiation does not belong in it. */
void
tsubst_assert_unbound(void)
{
    assert(g_tsubst == NULL && g_tsubst_n == 0 &&
           "build-once precompute entered with a generic substitution "
           "bound: its result would encode one instantiation's types");
}

/* @ref tsubst_bound (codegen_types_internal.h). */
bool
tsubst_bound(void)
{
    return g_tsubst_n > 0;
}

/* Resolve a type variable T to its bound concrete type under the active
 * substitution; any other type (or none active) is returned unchanged. */
const struct velo_lang_type *
tsubst_resolve(const struct velo_lang_type *t)
{
    if (t == NULL || t->kind != VELO_LT_VAR || t->sdecl == NULL) {
        return t;
    }
    for (int i = 0; i < g_tsubst_n; i++) {
        const velo_ast_node_t *v = g_tsubst[i].tvar;
        if (v == t->sdecl ||
            (v->text_len == t->sdecl->text_len &&
             memcmp(v->text, t->sdecl->text, v->text_len) == 0)) {
            return g_tsubst[i].to;
        }
    }
    return t;
}

/* @ref tsubst_deep (codegen_types_internal.h). */
const struct velo_lang_type *
tsubst_deep(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    if (r == NULL || r->kind == VELO_LT_VAR || type_is_concrete(r)) {
        return r;
    }
    if (!g_tsubst_arena_live) {
        velo_arena_init(&g_tsubst_arena, 0);
        g_tsubst_arena_live = true;
    }
    struct velo_lang_type *c = velo_arena_alloc(&g_tsubst_arena, sizeof *c);
    const struct velo_lang_type **elems =
        r->elems != NULL && r->nelems > 0
            ? (const struct velo_lang_type **)velo_arena_alloc(
                  &g_tsubst_arena, r->nelems * sizeof elems[0])
            : NULL;
    if (c == NULL || (r->elems != NULL && r->nelems > 0 && elems == NULL)) {
        return r; /* out of memory: still open, so its asker declines */
    }
    *c = *r;
    c->elem = tsubst_deep(r->elem);
    c->key = tsubst_deep(r->key);
    if (elems != NULL) {
        for (uint32_t i = 0; i < r->nelems; i++) {
            elems[i] = tsubst_deep(r->elems[i]);
        }
        c->elems = elems;
        /* A tuple whose positions now agree is uniform, as the checker types
         * the value built for it (tuple_of_n). */
        bool same = r->kind == VELO_LT_TUPLE && r->elem == NULL;
        for (uint32_t i = 1; same && i < r->nelems; i++) {
            same = velo_lang_type_eq(elems[i], elems[0]);
        }
        if (same) {
            c->elem = elems[0];
        }
    }
    return c;
}

/* @ref tsubst_deep_fini (codegen_types_internal.h). */
void
tsubst_deep_fini(void)
{
    if (g_tsubst_arena_live) {
        velo_arena_fini(&g_tsubst_arena);
        g_tsubst_arena_live = false;
    }
}

/* The nominal (struct or enum) declaration behind a type, resolving a generic
 * type variable through the active substitution first — so a `T` bound to a
 * struct yields that struct's decl (its ctype is CT_STRUCT, so its C type name
 * must come from the concrete decl, not the unresolved T). NULL for a
 * non-nominal type. Identity for non-generic code (tsubst_resolve is a no-op).
 */
const velo_ast_node_t *
nominal_decl(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return (r != NULL && (r->kind == VELO_LT_STRUCT || r->kind == VELO_LT_ENUM))
               ? r->sdecl
               : NULL;
}

static bool native_literal_subject_uncomparable(const velo_ast_node_t *pat);
static bool native_literal_class_mismatch(const velo_ast_node_t *pat);

/* Backlog whether a literal PATTERN node @p pat is PROVABLY a
 * cross-enum mismatch (or a literal over a subject no scalar can equal,
 * native_literal_subject_uncomparable, or a str-vs-number literal,
 * native_literal_class_mismatch), so the comparison it would
 * otherwise emit can never be true. `check_pattern`'s PAT_LITERAL arm
 * (typecheck.c) records the SUBJECT's type on @p pat itself — for a bare
 * literal pattern, each alternative of an or-pattern (its PAT_OR arm
 * re-checks every alt against the same subject), AND each element of a
 * sequence pattern (its PAT_SEQUENCE arm checks every position/element
 * sub-pattern against the tuple POSITION's or the list ELEMENT's type) —
 * while @p pat->a keeps the literal's OWN type. Comparing the two nominal
 * decls is exactly the checker's ordinary `==` rule for enums
 * (eq_comparable, typecheck.c: "an enum compares ONLY to the SAME enum"),
 * which a pattern never enforces because the cross-kind case (`case 5:` on a
 * str subject) is intentionally legal and simply never matches.
 * `native_enum_pattern_ok` / `native_list_pattern_ok` (codegen_gate_pattern.c)
 * admit any enum-typed literal here (their ctype bucket CT_ENUM does not carry
 * enum IDENTITY), so the gate is not the place this is caught:
 *   - a plain enum SUBJECT's velo__match<seq> temp is declared as the real C
 *     `enum <Name>`, so comparing it against a DIFFERENT enum's member is
 *     `-Werror=enum-compare` in the emitted C (lower_int_pattern_cond);
 *   - a TUPLE position keeps its own per-position field's real C enum type
 *     (`velo__match<seq>.velo__p<k>`), so the identical clash reaches there
 *     too (the inline literal test in lower_tuple_match_arm);
 *   - a LIST element's slot is a plain `int64_t` (no enum-vs-enum C type
 *     exists to clash), so it COMPILES either way — but without this check
 *     it would compare the raw ordinal and could spuriously match, which is
 *     a cross-backend DIVERGENCE from the VM's fold rather than a compile
 *     failure (lower_seq_elem_literal_cmp, shared by the sync and async
 *     list-arm emitters).
 * Folding here (rather than declining the whole match, the pattern the
 * CT_STRUCT subject case uses two arms up) is what a mixed or-pattern or
 * sequence needs: a dead alternative/position must not stop its LIVE
 * siblings, or the arm's own wildcard/capture, from lowering. The VM's
 * compiler.c pattern_never_matches folds the identical shape by the
 * identical rule (compiler.c's pattern_class/pattern_enum_decl) for every
 * one of these positions, so both backends agree throughout that the
 * comparison never matches — this is the native side of that one contract,
 * not a second one. */
bool
native_pattern_lit_dead(const velo_ast_node_t *pat)
{
    if (native_literal_subject_uncomparable(pat) ||
        native_literal_class_mismatch(pat)) {
        return true;
    }
    const velo_ast_node_t *subj_decl = nominal_decl(pat->rtype);
    const velo_ast_node_t *lit_decl = nominal_decl(pat->a->rtype);
    return subj_decl != NULL && lit_decl != NULL && subj_decl != lit_decl;
}

bool
native_or_alt_dead(const velo_ast_node_t *alt)
{
    return alt != NULL && alt->kind == VELO_AST_PATTERN &&
           alt->aux == VELO_AST_PAT_LITERAL && native_pattern_lit_dead(alt);
}

bool
pattern_is_none_literal(const velo_ast_node_t *pat)
{
    return velo_ast_pattern_is_none(pat);
}

bool
native_none_pos_ok(const velo_ast_node_t *pat)
{
    if (!pattern_is_none_literal(pat)) {
        return false;
    }
    cg_ctype_t t = ctype_of(pat);
    return t == CT_STRUCT || ct_is_cgproto(t);
}

/* Whether literal pattern @p pat's SUBJECT type (recorded on the pattern by
 * the checker) is a kind no scalar literal can equal. */
static bool
native_literal_subject_uncomparable(const velo_ast_node_t *pat)
{
    const struct velo_lang_type *t =
        pat->rtype != NULL ? tsubst_resolve(pat->rtype) : NULL;
    if (t == NULL || t->nullable) {
        return false; /* `case None:` over a pointer-payload `T | None` */
    }
    if (velo_ast_pattern_is_none(pat)) {
        /* `case None:` over a scalar the checker narrowed out of its
         * `T | None` (`v: int | None = 3`): no value of it is None. */
        switch (t->kind) {
        case VELO_LT_INT:
        case VELO_LT_FLOAT:
        case VELO_LT_BOOL:
        case VELO_LT_CHAR:
        case VELO_LT_ENUM:
        case VELO_LT_STRING:
            return true;
        default:
            break;
        }
    }
    switch (t->kind) {
    case VELO_LT_LIST:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_TUPLE:
    case VELO_LT_ARRAY:
    case VELO_LT_CHAN:
    case VELO_LT_RANGE:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_FUNC:
    case VELO_LT_FUTURE:
        return true;
    default:
        return false;
    }
}

typedef enum { LC_NONE, LC_STRING, LC_NUMBER } lit_class_t;

/* A type's comparability class: a string, a number-class scalar (int, float,
 * bool, char, enum) or neither (the VM's compiler_expr.c pattern_class). A
 * nullable type is LC_NONE: it declines rather than folds. */
static lit_class_t
literal_class_of(const struct velo_lang_type *t)
{
    t = t != NULL ? tsubst_resolve(t) : NULL;
    if (t == NULL || t->nullable) {
        return LC_NONE;
    }
    switch (t->kind) {
    case VELO_LT_STRING:
        return LC_STRING;
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_CHAR:
    case VELO_LT_ENUM:
        return LC_NUMBER;
    default:
        return LC_NONE;
    }
}

/* Whether literal pattern @p pat pairs a string with a number-class scalar
 * (`case 5:` over a str subject, `case "a":` over an int): it never matches,
 * as the VM folds it (pattern_never_matches). */
static bool
native_literal_class_mismatch(const velo_ast_node_t *pat)
{
    if (pat->a == NULL || velo_ast_pattern_is_none(pat)) {
        return false;
    }
    lit_class_t s = literal_class_of(pat->rtype);
    lit_class_t l = literal_class_of(pat->a->rtype);
    return s != LC_NONE && l != LC_NONE && s != l;
}

/* Whether a `match` arm's pattern is a DEAD literal: a literal
 * (or an or-pattern of only literals) of the other class than its subject
 * (native_literal_class_mismatch), or over a subject the VM cannot compare a
 * scalar with -- a list / dict / set / tuple / array / channel / range /
 * handle / function / future. The checker refuses such an arm outside a
 * monomorphized clone; inside a clone it is the instantiation's dead
 * arm (`T = List[int]` for a `case 1:`), which the VM folds to a skip
 * (compiler.c pattern_never_matches, PC_UNCOMPARABLE). This is the native
 * twin: the gate admits the arm and lower_native_match emits it as
 * `if (0) {...}` (lower_dead_match_arm), so its hoisted locals and the end
 * label stay referenced. Read by the sync, async and generator match gates
 * (codegen_gate_stmt.c, codegen_gate_park.c) and by lower_native_match and
 * emit_goto_match_arm_test, which jumps past the arm's test. The same
 * uncomparable-subject rule makes a literal SUB-pattern dead
 * (native_pattern_lit_dead). */
bool
native_match_arm_dead(const velo_ast_node_t *arm)
{
    return arm != NULL && native_match_pat_dead(arm->a);
}

/* The pattern half of native_match_arm_dead, for the goto machines' arm test
 * (emit_goto_match_arm_test), which holds the pattern and not the arm. */
bool
native_match_pat_dead(const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (alt == NULL || alt->aux != VELO_AST_PAT_LITERAL ||
                !(native_literal_subject_uncomparable(alt) ||
                  native_literal_class_mismatch(alt))) {
                return false;
            }
        }
        return pat->items.count > 0;
    }
    return pat->aux == VELO_AST_PAT_LITERAL &&
           (native_literal_subject_uncomparable(pat) ||
            native_literal_class_mismatch(pat));
}

/* The 0-based position of type parameter @p name among generic struct @p
 * sdecl's parameters (sdecl->c), or -1. A struct instance keeps its 1st/2nd
 * type argument in the recorded type's elem/key, so this maps a field's type
 * variable to the concrete argument. */
static int
tparam_index_by_name(const velo_ast_node_t *sdecl, const char *name,
                     uint32_t len)
{
    if (sdecl->c == NULL) {
        return -1;
    }
    for (size_t i = 0; i < sdecl->c->items.count; i++) {
        const velo_ast_node_t *tp = sdecl->c->items.items[i];
        if (tp->text_len == len && memcmp(tp->text, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Bind generic struct @p sdecl's type parameters to instance @p inst's
 * arguments — {T -> int} for `Wrap[int]` — into @p out (>= 2 entries), and
 * return the count.
 *
 * This is what a field whose type CONTAINS a parameter needs, and
 * field_tparam_arg does not give. field_tparam_arg resolves a field that IS a
 * parameter (`value: T`), returning the concrete arg directly. A field like
 * `inner: Box[T]` keeps its `T` INSIDE the annotation, so nothing resolves it
 * unless a substitution is ACTIVE while the field type is mangled — the same
 * g_tsubst the task path sets, which ctype_of_type and mangle_ctype_walk
 * already consult at every level. Without it that inner `T` mangles to the
 * CT_OTHER "x" fallback (`velo_user_Box___G___x`) and the C does not compile.
 *
 * A struct's parameters are elem (index 0) and key (index 1), the same two
 * slots struct_suffix_args reads — so this cannot bind a third even if the
 * grammar grew one, and matches the suffix it must agree with. */
int
struct_inst_subst(const velo_ast_node_t *sdecl,
                  const struct velo_lang_type *inst, struct tsubst_entry *out)
{
    if (sdecl->c == NULL || inst == NULL) {
        return 0;
    }
    int n = 0;
    for (size_t i = 0; i < sdecl->c->items.count && i < 2; i++) {
        const struct velo_lang_type *arg =
            tsubst_deep(i == 0 ? inst->elem : inst->key);
        /* Still open: binding it would define the parameter by itself. */
        if (arg == NULL || !type_is_concrete(arg)) {
            continue;
        }
        out[n].tvar = sdecl->c->items.items[i];
        out[n].to = arg;
        n++;
    }
    return n;
}

/* If field @p f's declared type is one of generic struct @p sdecl's type
 * parameters, the concrete type bound to it by instance @p inst (its args live
 * in inst->elem / inst->key); else NULL (an ordinary concrete field type). */
static const struct velo_lang_type *
field_tparam_arg(const velo_ast_node_t *sdecl,
                 const struct velo_lang_type *inst, const velo_ast_node_t *f)
{
    const struct velo_lang_type *ft = f->a != NULL ? f->a->rtype : NULL;
    int idx = -1;
    if (ft != NULL && ft->kind == VELO_LT_VAR && ft->sdecl != NULL) {
        idx = tparam_index_by_name(sdecl, ft->sdecl->text, ft->sdecl->text_len);
    } else if (f->a != NULL && f->a->text_len > 0) {
        idx = tparam_index_by_name(sdecl, f->a->text, f->a->text_len);
    }
    return idx == 0 ? inst->elem : idx == 1 ? inst->key : NULL;
}

/* A field's native C type / struct decl, resolving a generic type parameter to
 * the concrete argument of the struct instance @p inst (NULL for a non-generic
 * struct). */
cg_ctype_t
field_ctype(const cg_t *cg, const velo_ast_node_t *sdecl,
            const struct velo_lang_type *inst, const velo_ast_node_t *f)
{
    if (inst != NULL) {
        const struct velo_lang_type *arg = field_tparam_arg(sdecl, inst, f);
        if (arg != NULL) {
            return ctype_of_type(arg);
        }
    }
    /* A native `@extern` struct's field is a fixed-width boundary type; codegen
     * treats it as its velo-facing int/float (only a native extern struct can
     * carry one — the checker rejects fixed-width fields elsewhere). The
     * precise C width for by-pointer passing is handled at the call boundary
     * later. */
    if (f->a != NULL) {
        int ct = velo_lang_extern_ann_ctype(f->a, true);
        if (ct != VELO_EXTERN_NOT_SCALAR && ct != VELO_EXTERN_INT &&
            ct != VELO_EXTERN_VOID) {
            return velo_lang_extern_ctype_is_float((velo_extern_ctype_t)ct)
                       ? CT_FLOAT
                       : CT_INT;
        }
    }
    return annotation_ctype(cg, f->a);
}

const velo_ast_node_t *
field_struct(const cg_t *cg, const velo_ast_node_t *sdecl,
             const struct velo_lang_type *inst, const velo_ast_node_t *f)
{
    if (inst != NULL) {
        const struct velo_lang_type *arg = field_tparam_arg(sdecl, inst, f);
        if (arg != NULL) {
            return (arg->kind == VELO_LT_STRUCT || arg->kind == VELO_LT_ENUM)
                       ? arg->sdecl
                       : NULL;
        }
    }
    return annotation_struct(cg, f->a);
}

/* A field's instance TYPE (for a struct-typed field's mangled name): the
 * concrete argument bound to a generic type parameter, else the field's
 * recorded annotation type. */
const struct velo_lang_type *
field_type(const velo_ast_node_t *sdecl, const struct velo_lang_type *inst,
           const velo_ast_node_t *f)
{
    if (inst != NULL) {
        const struct velo_lang_type *arg = field_tparam_arg(sdecl, inst, f);
        if (arg != NULL) {
            return arg;
        }
    }
    const struct velo_lang_type *ft = f->a != NULL ? f->a->rtype : NULL;
    if (inst != NULL && ft != NULL && ft->kind == VELO_LT_OPTIONAL &&
        ft->elem != NULL && ft->elem->kind == VELO_LT_VAR) {
        /* a `T | None` field: concrete under the instance, so a reader with
         * no binding active (a constructor argument's wrap) can name it */
        struct tsubst_entry sub[2];
        int nsub = struct_inst_subst(sdecl, inst, sub);
        tsubst_saved_t save = tsubst_bind(sub, nsub);
        ft = tsubst_deep(ft);
        tsubst_restore(save);
    }
    return ft;
}

/* Whether @p t holds a type of @p kind at any depth: elem, key and the
 * per-position `elems` of a FUNC or TUPLE. ONE walk behind type_is_concrete
 * and type_mentions_any, so the two cannot disagree on where a type's parts
 * live. */
static bool
type_holds_kind(const struct velo_lang_type *t, velo_lang_type_kind_t kind)
{
    if (t == NULL) {
        return false; /* an untyped element holds nothing */
    }
    if (t->kind == kind) {
        return true;
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (type_holds_kind(t->elems[i], kind)) {
            return true;
        }
    }
    return type_holds_kind(t->elem, kind) || type_holds_kind(t->key, kind);
}

/* True if @p t is FULLY concrete — no type variable anywhere in it, however
 * deep. A partially-generic argument (`Box[Box[T]]`, elem `Box[T]`, still
 * holding a `T`) is not a specialization: the specialization is minted when the
 * enclosing generic substitutes T. Collecting it emits a bogus `Box[Box[T]]`
 * definition, and — once T is bound to a type CONTAINING it (as struct field
 * emission does) — loops arg_differs forever. The instantiation filters below
 * must not check only the TOP-LEVEL `elem->kind != VAR`, which a var one level
 * down slips past.
 *
 * It walks elem/key and a FUNC's / TUPLE's per-position `elems` (a
 * signature's parameter types are recorded there, its return in `elem`): a
 * generic struct's field may be a function of its type parameter
 * (`f: (T) -> T`), so an instantiation argument such as
 * `Cell[(T) -> int]` must read as NOT concrete while its signature holds a
 * var, in a parameter as in the return. */
bool
type_is_concrete(const struct velo_lang_type *t)
{
    return !type_holds_kind(t, VELO_LT_VAR);
}

/* @ref type_mentions_any (codegen_types_internal.h). */
bool
type_mentions_any(const struct velo_lang_type *t)
{
    return type_holds_kind(t, VELO_LT_ANY);
}

/* @ref struct_decl_is_generic (codegen_types_internal.h). */
bool
struct_decl_is_generic(const velo_ast_node_t *sd)
{
    return velo_ast_decl_is_generic(sd);
}

/* A node typed as generic struct @p sdecl with fully concrete arguments. */
static bool
node_is_struct_inst(const velo_ast_node_t *n, const velo_ast_node_t *sdecl)
{
    return n->rtype != NULL && n->rtype->kind == VELO_LT_STRUCT &&
           n->rtype->sdecl == sdecl && n->rtype->elem != NULL &&
           type_is_concrete(n->rtype->elem) && type_is_concrete(n->rtype->key);
}

typedef struct {
    const velo_ast_node_t *sdecl;
    const struct velo_lang_type *found;
} struct_inst_q_t;

static velo_ast_visit_t
find_struct_inst_visit(const velo_ast_node_t *n, void *ctx)
{
    struct_inst_q_t *q = ctx;
    if (node_is_struct_inst(n, q->sdecl)) {
        q->found = n->rtype;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The recorded concrete instantiation of generic struct @p sdecl found in @p
 * n's subtree — a node typed as this struct with a fully concrete first
 * argument (Box[int] or Box[Box[int]], not Box[T] or Box[Box[T]]). */
static const struct velo_lang_type *
find_struct_inst(const velo_ast_node_t *n, const velo_ast_node_t *sdecl)
{
    struct_inst_q_t q = {sdecl, NULL};
    (void)velo_ast_visit(n, find_struct_inst_visit, &q);
    return q.found;
}

/* The single concrete instantiation of generic struct @p sdecl in the program,
 * or NULL when it has no concrete use; for a MULTIPLY-instantiated struct this
 * returns the first found. That is enough for all three callers:
 * struct_is_multi only needs SOME representative to compare the rest against,
 * struct_single_inst is on the not-multi path where first == only, and
 * struct_emits_nothing needs just the NULL/non-NULL bit. The multi EMIT path
 * enumerates with collect_struct_insts. */
static const struct velo_lang_type *
struct_instantiation(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const struct velo_lang_type *r =
            find_struct_inst(cg->prog->items.items[i], sdecl);
        if (r != NULL) {
            return r;
        }
    }
    return NULL;
}

/* The payload of optional @p t, resolved and flattened (`(T | None) | None`
 * at T = an optional is that optional's payload): what arg_differs and
 * mangle_ctype_walk name a by-value optional by. */
static const struct velo_lang_type *
opt_payload(const struct velo_lang_type *t)
{
    const struct velo_lang_type *pt =
        tsubst_resolve(t != NULL ? t->elem : NULL);
    if (pt != NULL && pt->kind == VELO_LT_OPTIONAL) {
        pt = tsubst_resolve(pt->elem);
    }
    return pt;
}

/* Whether two type arguments would monomorphize to different specializations.
 * Comparing the resolved native ctype catches every case where the single
 * (unmangled) specialization would mismatch a use site — including two args
 * that share a top kind but map to distinct native C types
 * (Dict[str,int]=CT_DICT_SI vs Dict[int,int]=CT_DICT_II; List[int]=CT_LIST_I64
 * vs List[str]=CT_OTHER). A distinct nominal struct/enum (both
 * CT_STRUCT/CT_ENUM) is also distinct.
 *
 * THIS AND mangle_ctype_walk ANSWER THE SAME QUESTION and must agree: one
 * decides how many specializations there ARE, the other what each is CALLED.
 * When they disagree the emitter names a specialization it never defined, and
 * the C fails to link — which is exactly what happened when the name learned to
 * recurse and this did not: `Box[Box[int]]` and `Box[Box[str]]` share `Box`'s
 * sdecl, so this called them one instantiation while the name called them two.
 *
 * So the struct arm RECURSES, for the reason the name does: a generic struct's
 * C representation depends on its own arguments. The builtin arm deliberately
 * does not — `List[int]` and `List[str]` are both a `velo_list_i64 *`, one
 * specialization, one name. Erasure and recursion land in the same two places
 * in both functions. */
static bool
arg_differs(const struct velo_lang_type *a, const struct velo_lang_type *b)
{
    /* Resolve through the active substitution FIRST, exactly as
     * mangle_ctype_walk does — the two must answer the same question (how many
     * specializations there ARE vs what each is CALLED) at every depth, and
     * this is the one place they could drift. Concrete clones make it a no-op
     * today (no type variable reaches here); resolving anyway makes the
     * symmetry structural rather than incidental, so a future clone model that
     * left a live `T` reachable cannot make this under-count while the name
     * over-splits. */
    a = tsubst_resolve(a);
    b = tsubst_resolve(b);
    if (ctype_of_type(a) != ctype_of_type(b)) {
        return true;
    }
    if (a != NULL && (a->kind == VELO_LT_STRUCT || a->kind == VELO_LT_ENUM)) {
        if (b == NULL || a->sdecl != b->sdecl) {
            return true;
        }
        /* Same nominal decl. An ENUM is a plain C enum however it is reached,
         * so it is settled here; a generic STRUCT is not — its arguments are
         * part of its representation, and the recursion terminates because a
         * type argument is a strictly smaller type than the instance. */
        if (a->kind == VELO_LT_STRUCT) {
            return arg_differs(a->elem, b->elem) || arg_differs(a->key, b->key);
        }
    }
    /* A by-value OPTIONAL, mirroring mangle_ctype_walk's `None` arm: one
     * specialization per payload. */
    if (ctype_of_type(a) == CT_OPTIONAL) {
        return arg_differs(opt_payload(a), opt_payload(b));
    }
    /* A per-shape TUPLE, mirroring mangle_ctype_walk's arm position for
     * position — this is the drift this function's own doc warns about, and it
     * bit twice in one sitting: teaching only the NAME to split two tuple
     * shapes left this counting them as one specialization, so `Box` was
     * emitted once and the C still did not compile.
     *
     * Keyed on the CTYPE being CT_TUPLE, not on VELO_LT_TUPLE, because the two
     * arms must be reachable on exactly the same types: a UNIFORM tuple is
     * VELO_LT_TUPLE too but lowers to the shared velo_list_i64, where
     * mangle_token answers the shared list token and never reaches the
     * walk's arm.
     * Recursing on it here would over-split against a name that does not. */
    /* A FUNCTION type, mirroring mangle_ctype_walk's `Func` arm position
     * for position: `Box[(int) -> int]` and `Box[(str) -> str]`
     * are two specializations whose field types differ, and the NAME already
     * split them -- counting them as one emitted a single `Box` the second
     * construction could not be passed to (the C did not compile). */
    if (a != NULL && a->kind == VELO_LT_FUNC) {
        if (b == NULL || b->kind != VELO_LT_FUNC ||
            (a->elem == NULL) != (b->elem == NULL) || a->nelems != b->nelems) {
            return true;
        }
        for (uint32_t i = 0; i < a->nelems; i++) {
            if (arg_differs(a->elems != NULL ? a->elems[i] : NULL,
                            b->elems != NULL ? b->elems[i] : NULL)) {
                return true;
            }
        }
        return a->elem != NULL && arg_differs(a->elem, b->elem);
    }
    if (a != NULL && ctype_of_type(a) == CT_TUPLE && a->elems != NULL) {
        if (b == NULL || b->elems == NULL || a->nelems != b->nelems) {
            return true;
        }
        for (uint32_t i = 0; i < a->nelems; i++) {
            if (arg_differs(a->elems[i], b->elems[i])) {
                return true;
            }
        }
        return false;
    }
    return false;
}

/* @ref struct_insts_differ (codegen_types_internal.h). */
bool
struct_insts_differ(const struct velo_lang_type *a,
                    const struct velo_lang_type *b)
{
    return arg_differs(a, b);
}

/* The fixed C-identifier mangle token for a native ctype, or NULL for a nominal
 * type (struct/enum), whose token is its declaration name. Keyed on the NATIVE
 * ctype — exactly the distinction arg_differs draws — so two instantiations get
 * the same token iff they share a specialization, and a call site and the
 * matching definition always agree. A protocol value is a {tag, obj} pair
 * regardless of which protocol (one specialization -> one token). CT_OTHER is
 * the only non-native ctype (a generic there boxes and emits no native
 * definition), so its placeholder never collides.
 *
 * NO TOKEN IS A NAME A USER CAN DECLARE, since a nominal argument is spelled
 * by its declaration name in the same position: every token is a reserved
 * type name, alone or as a head followed by one variant token behind the
 * generic joint (a variant only ever follows its head, so it cannot be read
 * as a type). The `x` / `agg` placeholders are excepted: they are meant only
 * for a type argument that never lowers natively. */
static const char *
mangle_token(cg_ctype_t ct)
{
    switch (ct) {
    case CT_INT:
        return "int";
    case CT_FLOAT:
        return "float";
    case CT_BOOL:
        return "bool";
    case CT_STRING:
        return "str";
    case CT_LIST_I64:
        return "List" VELO_MANGLE_JOINT_GENERIC "i";
    case CT_SET_I64:
        return "Set" VELO_MANGLE_JOINT_GENERIC "i";
    case CT_SET_STR:
        return "Set" VELO_MANGLE_JOINT_GENERIC "s";
    case CT_SET_STRUCT:
        return "Set" VELO_MANGLE_JOINT_GENERIC "u";
    case CT_DICT_SI:
        return "Dict" VELO_MANGLE_JOINT_GENERIC "si";
    case CT_DICT_II:
        return "Dict" VELO_MANGLE_JOINT_GENERIC "ii";
    case CT_DICT_STRUCT:
        return "Dict" VELO_MANGLE_JOINT_GENERIC "su";
    case CT_RANGE:
        return "range";
    case CT_PROTOCOL:
        return "any" VELO_MANGLE_JOINT_GENERIC "p";
    case CT_FILE:
        return "File";
    case CT_SOCKET:
        return "Socket";
    case CT_CHAN:
        return "Chan";
    case CT_SHARED:
        return "Shared";
    case CT_SERVED:
        return "Served";
    case CT_FUNC:
        /* Structural: mangle_ctype_walk spells the
         * SIGNATURE (`Func`, the count, parameters, return), recursing per
         * position exactly as a tuple does -- two function types of different
         * shape must never share a typedef or a generic's specialization name
         * (the one token "func" made `Box[(int) -> int]` and `Box[(str) ->
         * str]` the same C struct). */
        return NULL;
    case CT_ARRAY:
        /* ONE token for every Array shape. Two Arrays of different dtypes are
         * the same C type (`velo_cgarray *`) — the dtype rides the ACCESSOR
         * call, not the pointer — so a per-dtype token would mint distinct
         * specializations of an identical C definition. The CT_LIST_I64
         * precedent, and the same reasoning. */
        return "Array";
    case CT_SUM:
        return "any" VELO_MANGLE_JOINT_GENERIC "s";
    case CT_STRUCT:
    case CT_ENUM:
        /* Nominal: the token is the declaration name. */
    case CT_TUPLE:
        /* Structural rather than nominal, but NULL for the same purpose —
         * mangle_ctype_walk's own arm names it, recursing per position.
         *
         * It must NOT sit below with CT_VOID / CT_ERRUNION, which have no
         * `return` and fall through to the `x` placeholder: putting it there
         * silently made an ERROR UNION answer NULL as well, changing a
         * neighbour's mangling on the way past. clang-tidy's branch-clone
         * check is what surfaced that.
         *
         * A tuple-instantiated generic does not box: `Box[Tuple[int, str]]`
         * and `Box[Tuple[int, float]]` both lower, so a shared `x` token
         * would emit ONE `struct velo_user_Box` for two representations. */
    case CT_OPTIONAL:
        /* Structural too: mangle_ctype_walk spells `None` and the payload. */
        return NULL;
    case CT_VOID:
        /* A task's "returns nothing" ctype, which is not a value type and so is
         * never a type ARGUMENT. Named anyway: the enum is handled exhaustively
         * here, and the compiler checks that — which is how a new ctype gets
         * caught rather than silently mangling as the fallback below. */
    case CT_ERRUNION:
        /* An error union as a generic's type argument: two distinct unions
         * would share any single token here (they differ by their error
         * SET), so a union does not name a specialization — the fallback
         * placeholder is only sound because a union-instantiated generic
         * boxes (its arg fails the native-instantiation classification the
         * same way CT_OTHER does). */
    case CT_OTHER:
        break;
    }
    return "x";
}

/* The type arguments a generic struct instance's suffix is built from (0 when
 * it is not multiply instantiated) — forward-declared because the type mangler
 * below recurses through it. */
static int struct_suffix_args(const cg_t *cg, const struct velo_lang_type *inst,
                              const struct velo_lang_type *args[2]);

static void
mangle_put(cg_mangle_sink_t *s, const char *text, size_t len)
{
    if (s->out != NULL) {
        fwrite(text, 1, len, s->out);
        return;
    }
    if (s->buf == NULL || s->cap == 0) {
        return;
    }
    size_t room = s->off + 1 < s->cap ? s->cap - 1 - s->off : 0;
    size_t n = len < room ? len : room;
    if (n < len) {
        /* SAY SO. A dropped byte here is a name that does not match the
         * definition it belongs to — a link error or a wrong cast, from an
         * --emit-c that exited 0. The sink is the one place every mangled name
         * passes through, so it is the one place that can notice. */
        s->cut = true;
    }
    memcpy(s->buf + s->off, text, n);
    s->off += n;
    s->buf[s->off] = '\0';
}

/* Write the C-identifier-safe mangling of a concrete instantiation type: what
 * names a monomorphized generic's specialization
 * (`velo_user_<name>___G___<t0>…`). The type resolves through the active
 * generic substitution, so a caller's T is already concrete here.
 *
 * THE DECISION, factored because two consumers must agree on it and cannot
 * share an output mechanism. They were once two copies of this if/else, which
 * is the shape that let the `__`->`___` sweep move one and miss the other.
 *
 * IT DISTINGUISHES C REPRESENTATIONS, NOT VELO TYPES, and that is why the two
 * arms differ so much:
 *
 * - A BUILTIN mangles to its ctype token and its element type is ERASED, ON
 *   PURPOSE. `List[int]` and `List[str]` are both a `velo_list_i64 *`, so
 *   `Box[List[int]]` and `Box[List[str]]` are the same C struct and SHOULD
 *   share one. Same for `chan`, `dict`, `set`. Erasure here is not a leak.
 * - A STRUCT is NOMINAL and its representation DEPENDS on its arguments —
 *   `Box[int]` holds an `int64_t`, `Box[str]` a `velo_cgstr *` — so the name
 *   must carry them, RECURSIVELY: answering only `sdecl->text` would resolve
 *   the SUBSTITUTION but never descend into the resolved type's own
 *   arguments, so `Box[Box[int]]` and `Box[Box[str]]` would both mint
 *   `velo_user_Box___GENERIC___Box`, `--emit-c` would exit 0, and the C
 *   would not compile.
 *
 * struct_suffix_args is what it recurses through, so the single-instantiation
 * rule (a struct instantiated one way carries NO suffix) holds at every depth
 * exactly as it does at the top — one rule, asked once. */
void
mangle_ctype_walk(cg_mangle_sink_t *s, const cg_t *cg,
                  const struct velo_lang_type *t)
{
    const char *tok = mangle_token(ctype_of_type(t));
    if (tok != NULL) {
        mangle_put(s, tok, strlen(tok));
        return;
    }
    const struct velo_lang_type *r = tsubst_resolve(t);
    /* A by-value OPTIONAL: the reserved head `None` (no type argument is
     * None alone), the joint, then its payload (`Box[int | None]` is
     * Box G None G int), so two payloads never share a specialization. */
    if (r != NULL && r->kind == VELO_LT_OPTIONAL) {
        mangle_put(s, "None", 4);
        mangle_put(s, VELO_MANGLE_JOINT_GENERIC, VELO_MANGLE_JOINT_GENERIC_LEN);
        mangle_ctype_walk(s, cg, opt_payload(r));
        return;
    }
    /* A FUNCTION type: the reserved head `Func`, the parameter count as its
     * own digit-only token, then each parameter and the return, every one
     * preceded by the generic joint and spelled by this same walk (so a
     * struct / tuple / nested function position names itself). The count
     * keeps a nested function self-delimiting: `(() -> int, int) -> int` is
     * Func G 2 G Func G 0 G int G int G int, which no other shape
     * concatenates to, and a digit-only token is never a type name. An opaque
     * `Func` (no recorded signature) mangles as `Func` alone -- it is never
     * native, so the name is never minted. ONE spelling: fn_sig_mangle (the
     * registry key) and the generic-suffix walk both come through here. */
    if (r != NULL && r->kind == VELO_LT_FUNC) {
        mangle_put(s, "Func", 4);
        if (r->elem == NULL) {
            return;
        }
        char nbuf[16];
        int w = snprintf(nbuf, sizeof nbuf, "%u", (unsigned)r->nelems);
        assert(w > 0 && (size_t)w < sizeof nbuf); /* arity <= TC_MAX_PARAMS */
        if (w > 0 && (size_t)w < sizeof nbuf) {
            mangle_put(s, VELO_MANGLE_JOINT_GENERIC,
                       VELO_MANGLE_JOINT_GENERIC_LEN);
            mangle_put(s, nbuf, (size_t)w);
        }
        for (uint32_t i = 0; i < r->nelems; i++) {
            mangle_put(s, VELO_MANGLE_JOINT_GENERIC,
                       VELO_MANGLE_JOINT_GENERIC_LEN);
            mangle_ctype_walk(s, cg, tsubst_resolve(r->elems[i]));
        }
        mangle_put(s, VELO_MANGLE_JOINT_GENERIC, VELO_MANGLE_JOINT_GENERIC_LEN);
        mangle_ctype_walk(s, cg, tsubst_resolve(r->elem));
        return;
    }
    /* A per-shape TUPLE: recurse per position, so two shapes can never share a
     * name. This walk already descends through a struct's own arguments, so a
     * position of any kind — including a STRUCT position — names itself here
     * with no new token table. (tup_cname_buf, the other structural namer,
     * cannot serve: it goes through ct_token_buf, which tokenizes no struct.)
     * The arity prefix is DEFENSIVE, not a required disambiguator, and the
     * reason first written here was wrong: `Tuple[int]` and `Tuple[int, int]`
     * are both UNIFORM (tuple_of_n sets `elem` whenever the positions agree),
     * so both lower to CT_LIST_I64 and never reach this arm at all. Two
     * heterogeneous shapes cannot concatenate alike either — every position is
     * preceded by its own joint. It is here to keep the name self-describing;
     * the head is the reserved `Tuple` and the count its own digit-only
     * token, as for a function. */
    if (r != NULL && ctype_of_type(r) == CT_TUPLE && r->elems != NULL &&
        r->nelems > 0) {
        mangle_put(s, "Tuple", 5);
        char nbuf[16];
        int w = snprintf(nbuf, sizeof nbuf, "%u", (unsigned)r->nelems);
        assert(w > 0 && (size_t)w < sizeof nbuf); /* arity is capped at 16 */
        if (w > 0 && (size_t)w < sizeof nbuf) {
            mangle_put(s, VELO_MANGLE_JOINT_GENERIC,
                       VELO_MANGLE_JOINT_GENERIC_LEN);
            mangle_put(s, nbuf, (size_t)w);
        }
        for (uint32_t i = 0; i < r->nelems; i++) {
            mangle_put(s, VELO_MANGLE_JOINT_GENERIC,
                       VELO_MANGLE_JOINT_GENERIC_LEN);
            mangle_ctype_walk(s, cg, tsubst_resolve(r->elems[i]));
        }
        return;
    }
    if (r != NULL && r->sdecl != NULL) {
        /* MODULE-qualify the struct's name in the mangling, exactly as
         * emit_user_name qualifies its C symbol — else two modules' same-named
         * structs used as a generic argument (`Box[a.Point]` + `Box[b.Point]`)
         * mangle to one `Box___G___Point` and the emitted C redefines the
         * struct. The base struct's own name is already qualified via
         * emit_user_name; this is the SUFFIX argument, which was bare. */
        const char *mod = NULL;
        const char *nm = NULL;
        uint32_t modlen = 0;
        uint32_t nmlen = 0;
        user_name_parts(cg, r->sdecl, &mod, &modlen, &nm, &nmlen);
        if (mod != NULL) {
            mangle_put(s, mod, modlen);
            mangle_put(s, VELO_MANGLE_JOINT_MODULE,
                       VELO_MANGLE_JOINT_MODULE_LEN);
        }
        mangle_put(s, nm, nmlen);
        const struct velo_lang_type *args[2];
        int n = struct_suffix_args(cg, r, args);
        for (int i = 0; i < n; i++) {
            mangle_put(s, VELO_MANGLE_JOINT_GENERIC,
                       VELO_MANGLE_JOINT_GENERIC_LEN);
            mangle_ctype_walk(s, cg, args[i]);
        }
        return;
    }
    mangle_put(s, "agg", 3);
}

/* Stream a type's mangling. UNBOUNDED by design — a struct's name goes out at
 * whatever length it has; a buffered caller uses a sink with a cap
 * (struct_suffix_buf, fn_sig_mangle). */
static void
emit_mangle_ctype(cg_t *cg, const struct velo_lang_type *t)
{
    cg_mangle_sink_t s = {.out = cg->out};
    mangle_ctype_walk(&s, cg, t);
}

typedef struct {
    const velo_ast_node_t *sdecl;
    const struct velo_lang_type *inst;
} find_other_inst_q_t;

static velo_ast_visit_t
find_other_inst_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *sdecl = ((find_other_inst_q_t *)ctx)->sdecl;
    const struct velo_lang_type *inst = ((find_other_inst_q_t *)ctx)->inst;
    if (n->rtype != NULL && n->rtype->kind == VELO_LT_STRUCT &&
        n->rtype->sdecl == sdecl && n->rtype->elem != NULL &&
        type_is_concrete(n->rtype->elem) && type_is_concrete(n->rtype->key) &&
        (arg_differs(n->rtype->elem, inst->elem) ||
         arg_differs(n->rtype->key, inst->key))) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
find_other_inst(const velo_ast_node_t *n, const velo_ast_node_t *sdecl,
                const struct velo_lang_type *inst)
{
    find_other_inst_q_t q = {sdecl, inst};
    return velo_ast_visit(n, find_other_inst_visit, &q);
}

/* True if generic struct @p sdecl is instantiated at a second, distinct
 * argument type somewhere — which the single-instantiation (no name-mangling)
 * lowering cannot represent, so the program stays boxed. */
static bool
struct_multiply_instantiated(const cg_t *cg, const velo_ast_node_t *sdecl,
                             const struct velo_lang_type *inst)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (find_other_inst(cg->prog->items.items[i], sdecl, inst)) {
            return true;
        }
    }
    return false;
}

/* True if generic struct @p sdecl is instantiated at 2+ distinct argument types
 * and so is name-mangled per specialization. A non-generic struct, or a generic
 * struct used at a single type, keeps its plain `velo_user_<Name>` (unchanged),
 * so only multi-instantiation structs pay the mangling. */
bool
struct_is_multi(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL || !struct_decl_is_generic(sdecl)) {
        return false;
    }
    const struct velo_lang_type *first = struct_instantiation(cg, sdecl);
    return first != NULL && struct_multiply_instantiated(cg, sdecl, first);
}

typedef struct {
    const velo_ast_node_t *sdecl;
    const struct velo_lang_type **insts;
    int *count;
    bool overflow;
} struct_insts_q_t;

static velo_ast_visit_t
collect_struct_insts_visit(const velo_ast_node_t *n, void *ctx)
{
    struct_insts_q_t *q = ctx;
    if (node_is_struct_inst(n, q->sdecl)) {
        const struct velo_lang_type *inst = n->rtype;
        bool seen = false;
        for (int k = 0; k < *q->count && !seen; k++) {
            if (!arg_differs(q->insts[k]->elem, inst->elem) &&
                !arg_differs(q->insts[k]->key, inst->key)) {
                seen = true;
            }
        }
        if (!seen) {
            if (*q->count >= VELO_CG_MAX_INSTS) {
                q->overflow = true;
                return VELO_AST_VISIT_STOP;
            }
            q->insts[(*q->count)++] = inst;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Collect generic struct @p sdecl's distinct concrete instantiations (by
 * arg_differs on the type args) at its use sites under @p n, into
 * insts[] / *count. Returns -1 if there are more than VELO_CG_MAX_INSTS.
 * Mirrors the task-side call-site collection (the dispatch arm only;
 * instantiations come from recorded use-site types, not call bindings). */
static int
collect_struct_insts_rec(const velo_ast_node_t *n, const velo_ast_node_t *sdecl,
                         const struct velo_lang_type **insts, int *count)
{
    struct_insts_q_t q = {sdecl, insts, count, false};
    (void)velo_ast_visit(n, collect_struct_insts_visit, &q);
    return q.overflow ? -1 : 0;
}

int
collect_struct_insts(const cg_t *cg, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type **insts)
{
    int count = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (collect_struct_insts_rec(cg->prog->items.items[i], sdecl, insts,
                                     &count) < 0) {
            return -1;
        }
    }
    return count;
}

/* The single non-generic / single-instantiation type for a struct (NULL for a
 * non-generic struct), used when it is not multiply instantiated. */
const struct velo_lang_type *
struct_single_inst(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    return struct_decl_is_generic(sdecl) ? struct_instantiation(cg, sdecl)
                                         : NULL;
}

/* An UNINSTANTIATED generic struct — declared with type parameters but never
 * used at a concrete type. It has no monomorphization to emit, so it emits
 * NOTHING (no typedef, ctor, or method — each would carry an unresolved `T`).
 * It is dead like an unused generic task; the program lowers around it. Both
 * struct_is_native (vacuously native) and every struct emit site skip it, in
 * lockstep. */
bool
struct_emits_nothing(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    return struct_decl_is_generic(sdecl) &&
           struct_instantiation(cg, sdecl) == NULL;
}

/* The STRUCT_DECL of a struct-typed expression (from its recorded rtype), or
 * NULL. A generic-typed expression (rtype is a type variable `T`) resolves
 * through the active substitution, so a `T`-typed value bound to a struct
 * yields that struct's decl. Struct-only (enums resolve elsewhere). */
const velo_ast_node_t *
expr_struct(const velo_ast_node_t *n)
{
    const struct velo_lang_type *r = tsubst_resolve(n->rtype);
    return (r != NULL && r->kind == VELO_LT_STRUCT) ? r->sdecl : NULL;
}

/* @ref cg_eu_value_role (codegen_types_internal.h). */
cg_eu_role_t
cg_eu_value_role(const struct velo_lang_type *ut, const velo_ast_node_t *val)
{
    ut = tsubst_resolve(ut);
    if (ut == NULL || ut->kind != VELO_LT_ERRUNION || ut->sdecl == NULL ||
        val == NULL) {
        return CG_EU_NONE;
    }
    cg_ctype_t vct = ctype_of(val);
    if (vct == CT_ERRUNION) {
        return CG_EU_UNION;
    }
    const velo_ast_node_t *esd = expr_struct(val);
    if (esd != NULL && esd->op == VELO_TOK_KW_ERROR) {
        if (esd == ut->sdecl) {
            return CG_EU_ERROR;
        }
        if (ut->sdecl->kind == VELO_AST_SUM_DECL) {
            for (size_t i = 0; i < ut->sdecl->items.count; i++) {
                if (ut->sdecl->items.items[i]->named_decl == esd) {
                    return CG_EU_ERROR;
                }
            }
        }
    }
    /* Anything else the checker admitted is the ok half's, coerced as a
     * value into that slot is (lower_eu_return_value); a `None ! E`'s ok
     * value is the None literal. */
    const struct velo_lang_type *ok = tsubst_resolve(ut->elem);
    if (ok == NULL) {
        return CG_EU_NONE;
    }
    if (ok->kind == VELO_LT_NONE) {
        return val->kind == VELO_AST_NONE || expr_is_none_typed(val)
                   ? CG_EU_OK
                   : CG_EU_NONE;
    }
    return CG_EU_OK;
}

/* @ref cg_struct_widens_to_cgproto (codegen_types_internal.h). */
const velo_ast_node_t *
cg_struct_widens_to_cgproto(cg_ctype_t target, const velo_ast_node_t *rhs)
{
    /* `rhs != NULL` restates ctype_of's own NULL-safety where the static
     * analyzer can see it (ctype_of is in another TU). */
    return ct_is_cgproto(target) && rhs != NULL && ctype_of(rhs) == CT_STRUCT
               ? expr_struct(rhs)
               : NULL;
}

/* The type args a generic struct instance's suffix is built from, into @p args
 * (at most 2); returns how many. Zero for a non-generic or singly-instantiated
 * struct (struct_is_multi), which keeps its plain `velo_user_<Name>`.
 *
 * The DECISION, shared by the streaming and buffered emitters below for the
 * same reason mangle_ctype_parts is: two copies of it drifted once already.
 * The args live in the instance type's elem (1st) and key (2nd), like
 * field_tparam_arg reads them. */
static int
struct_suffix_args(const cg_t *cg, const struct velo_lang_type *inst,
                   const struct velo_lang_type *args[2])
{
    const struct velo_lang_type *r = tsubst_resolve(inst);
    if (r == NULL || r->kind != VELO_LT_STRUCT ||
        !struct_is_multi(cg, r->sdecl)) {
        return 0;
    }
    int n = 0;
    if (r->elem != NULL) {
        args[n++] = r->elem;
    }
    if (r->sdecl->c->items.count >= 2 && r->key != NULL) {
        args[n++] = r->key;
    }
    return n;
}

/* Emit the mangled instantiation suffix for a generic struct instance type —
 * `Box[int]` -> "___G___int", `Pair[str, int]` ->
 * "___G___str___G___int" — so each
 * specialization is a distinct C struct. The only instantiation-suffix
 * emitter now — the task-side twin was excised with the dead generic
 * family (2026-08-18); the joint-reservation argument lives in mangle.h. */
static void
emit_struct_suffix(cg_t *cg, const struct velo_lang_type *inst)
{
    const struct velo_lang_type *args[2];
    int n = struct_suffix_args(cg, inst, args);
    for (int i = 0; i < n; i++) {
        fputs(VELO_MANGLE_JOINT_GENERIC, cg->out);
        emit_mangle_ctype(cg, args[i]);
    }
}

/* Emit a struct's monomorphized C name
 * `velo_user_<Name>[___G___<t0>[___G___<t1>]]`
 * (the `struct `/`enum ` keyword is emitted by the caller). @p inst is the
 * struct's full instance type for the suffix (NULL / non-generic -> no suffix).
 */
void
emit_struct_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                  const struct velo_lang_type *inst)
{
    /* ASSERT FIRST, THEN cg_fail: the caller resolves the decl, and a caller
     * that did not is a decline in Release rather than a NULL deref. */
    bool have_decl = sdecl != NULL;
    assert(have_decl);
    if (!have_decl) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a struct type reached the emitter with no declaration");
        return;
    }
    emit_user_name(cg, cg->user_prefix, sdecl);
    emit_struct_suffix(cg, inst);
}

/* Emit the mangled constructor name `velo_new_<Name>[___<t0>…]` for a struct
 * instantiation (the value form of `Name(…)`), matching emit_struct_cname's
 * suffix so construction sites and the definition agree. */
void
emit_ctor_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                const struct velo_lang_type *inst)
{
    emit_user_name(cg, "velo_new_", sdecl);
    emit_struct_suffix(cg, inst);
}

/* Emit the mangled deep-copy fn name
 * `velo_cguser_<Name>[___G___<t0>…]___I___copy` for a struct instantiation,
 * matching emit_struct_cname's suffix so the copy fn DEFINITION and every CALL
 * site agree — a MULTIPLY-instantiated generic gets one copy fn per
 * instantiation (a graph node's worker appends `___I___rec`). The operation
 * follows the internal joint, so no struct name can spell another struct's
 * copy (the helper GC keys on the name). The suffix is empty for a non-multi
 * struct.
 */
void
emit_copy_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                const struct velo_lang_type *inst)
{
    emit_user_name(cg, "velo_cguser_", sdecl);
    emit_struct_suffix(cg, inst);
    fputs(VELO_MANGLE_JOINT_INTERNAL "copy", cg->out);
}

/* Buffered form of emit_struct_suffix, into @p buf (empty for a non-multi
 * struct), for a mangled struct cast assembled in a buffer: struct_suffix_buf's
 * one sink, so @p cap is the only bound on the whole suffix.
 *
 * REFUSES on truncation rather than returning a short name, which would not
 * match the definition it names. Unreachable from a gated program: its one
 * caller is a CT_STRUCT container-slot cast (the `for k in <dict>` key read),
 * and ctype_of_type gives CT_DICT_STRUCT only for a key whose decl is not
 * generic (!struct_decl_is_generic), the same test struct_is_multi fails on,
 * so the suffix is empty. */
void
struct_suffix_str(char *buf, size_t cap, cg_t *cg,
                  const struct velo_lang_type *inst)
{
    if (!struct_suffix_buf(cg, inst, buf, cap)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a generic struct's mangled name is too long to lower "
                "natively");
    }
}

/* @ref struct_suffix_buf (codegen_types_internal.h). */
bool
struct_suffix_buf(const cg_t *cg, const struct velo_lang_type *inst, char *buf,
                  size_t cap)
{
    buf[0] = '\0';
    const struct velo_lang_type *args[2];
    int n = struct_suffix_args(cg, inst, args);
    cg_mangle_sink_t s = {.buf = buf, .cap = cap};
    for (int i = 0; i < n; i++) {
        mangle_put(&s, VELO_MANGLE_JOINT_GENERIC,
                   VELO_MANGLE_JOINT_GENERIC_LEN);
        mangle_ctype_walk(&s, cg, args[i]);
    }
    return !s.cut;
}
