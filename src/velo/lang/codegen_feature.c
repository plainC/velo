/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The program-wide feature latches that program_is_native and the emitters
 * read (program_has_native_lists / _strings / _sets / ...,
 * program_has_fallible, the @extern runtime-call scans, print / io / file
 * use, channels, sockets, futures). The spawn graph build
 * (cg_spawn_graph_build) and the reachability and emission-shape predicates
 * over it live in codegen_feature_spawn.c. Split out of codegen.c; see that
 * file's header for the family. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/chan_bind_plan.h" /* velo_lang_chan_binding_releases */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h"       /* velo_dtype_name (array helpers) */
#include "velo/lang/extern_ffi.h"  /* fixed-width field classification */
#include "velo/lang/extern_plan.h" /* the recorded @extern plan */
#include "velo/lang/meta.h"
#include "velo/lang/placement.h" /* velo_lang_spawn_placement */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

static bool call_name_is(const velo_ast_node_t *n, const char *name,
                         uint32_t len);

/* True if @p n's subtree involves a native int list (by recorded type — a
 * literal, a list-typed variable/param, or a comprehension-built list). A
 * UNIFORM tuple shares CT_LIST_I64, so it counts too (hetero declines). */
static velo_ast_visit_t
node_has_list_literal_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_LIST_I64) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_list_literal(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_list_literal_visit, NULL);
}

/* True if @p n's subtree holds an `x.copy()` whose receiver is a
 * sum or protocol -- the shape that needs velo_cgproto_shallow. */
static velo_ast_visit_t
node_has_proto_copy_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_CALL && call_is(n, VELO_AST_CALL_BUILTIN_COPY) &&
        n->items.count == 1 &&
        (ctype_of(n->items.items[0]) == CT_SUM ||
         ctype_of(n->items.items[0]) == CT_PROTOCOL)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_proto_copy(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_proto_copy_visit, NULL);
}

bool
program_needs_proto_shallow(const cg_t *cg)
{
    return program_any_fn(cg, node_has_proto_copy);
}

/* True if @p n's subtree holds an `x.deepcopy()` whose
 * receiver's resolved static type satisfies @p pred (with @p ctx). */
typedef struct {
    const cg_t *cg;
    bool (*pred)(const cg_t *, const struct velo_lang_type *, const void *);
    const void *ctx;
} deepcopy_of_q_t;

static velo_ast_visit_t
node_has_deepcopy_of_visit(const velo_ast_node_t *n, void *vq)
{
    const deepcopy_of_q_t *q = vq;
    if (n->kind == VELO_AST_CALL &&
        call_is(n, VELO_AST_CALL_BUILTIN_DEEPCOPY) && n->items.count == 1 &&
        q->pred(q->cg, tsubst_resolve(n->items.items[0]->rtype), q->ctx)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_deepcopy_of(const cg_t *cg, const velo_ast_node_t *n,
                     bool (*pred)(const cg_t *, const struct velo_lang_type *,
                                  const void *),
                     const void *ctx)
{
    deepcopy_of_q_t q = {cg, pred, ctx};
    return velo_ast_visit(n, node_has_deepcopy_of_visit, &q);
}

/* @ref program_deepcopies (codegen_feature_internal.h). Every declaration
 * program_any_fn_all walks -- a task, a struct's fields and its methods, an
 * enum's methods -- so it over-latches (a deepcopy in a body that emits
 * nothing still counts: a dead `static` helper, never a missing one). */
bool
program_deepcopies(const cg_t *cg,
                   bool (*pred)(const cg_t *, const struct velo_lang_type *,
                                const void *),
                   const void *ctx)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL &&
            node_has_deepcopy_of(cg, d, pred, ctx)) {
            return true;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            node_has_deepcopy_of(cg, d->b, pred, ctx)) {
            return true;
        }
        if (d->kind == VELO_AST_STRUCT_DECL) {
            for (size_t fi = 0; fi < d->items.count; fi++) {
                if (node_has_deepcopy_of(cg, d->items.items[fi], pred, ctx)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* True if @p pred holds over any native function's decl — a task, or a struct
 * method (a TASK_DECL in the struct's method container, emitted as its own
 * native function) — or over a struct's FIELD items (annotations + default
 * exprs). Every body-feature detector routes through this so a method body is
 * scanned exactly like a task body; the FIELD walk keeps the include/feature
 * detectors honest for a type that appears ONLY in a field — a tuple field's
 * str position (or a plain str field with an unread default) once emitted
 * velo_cgstr with the cgobj prelude off, generated C the compiler rejected
 * (review-caught; the gate/emitter-agreement rule).
 *
 * The iteration domain is scoped to decls that EMIT code (the spawn-graph
 * axis, queue item l): a task none of whose emission sources fire is
 * skipped (task_body_emitted — the enumerated union of the plain-fn arm,
 * the async arm and the closure-helper registry), and an uninstantiated
 * generic struct emits neither fields nor methods (struct_emits_nothing).
 * A feature seen only inside a skipped body must not latch runtime
 * machinery into C that never references it. The domain is a CONSERVATIVE
 * SUBSET of "emits nothing is skipped": an uninstantiated generic TASK
 * also emits nothing and is still scanned — that direction only
 * over-latches, which is dead-but-compilable machinery, never the exit-4
 * class. Skip conditions are the emitter's own named predicates
 * (task_emits_async_run is called by both emission arms), which is what
 * keeps the two domains from drifting apart.
 *
 * ONE latch deliberately does NOT route through this filter:
 * native_has_chan_cap (see its assignment site) — task_body_emitted
 * reads task_needs_async_lowering, whose sync/async ruling itself reads
 * native_has_chan_cap, and the flag is also read PRE-GATE, where
 * narrowing changes acceptance. program_any_fn_all is its walker. */
bool
program_any_fn_all(const cg_t *cg, bool (*pred)(const velo_ast_node_t *))
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && pred(d)) {
            return true;
        }
        if (d->kind == VELO_AST_STRUCT_DECL) {
            for (size_t fi = 0; fi < d->items.count; fi++) {
                if (pred(d->items.items[fi])) {
                    return true;
                }
            }
        }
        /* An enum's `items` are bare int-valued member IDENTs, not a typed
         * field list — no `pred` here asks anything meaningful of one, so
         * only the methods container is walked, mirroring a
         * struct's `->b` half exactly. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (pred(d->b->items.items[m])) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool
program_any_fn(const cg_t *cg, bool (*pred)(const velo_ast_node_t *))
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && task_body_emitted(cg, d) &&
            pred(d)) {
            return true;
        }
        if (d->kind == VELO_AST_STRUCT_DECL) {
            if (struct_emits_nothing(cg, d)) {
                continue;
            }
            for (size_t fi = 0; fi < d->items.count; fi++) {
                if (pred(d->items.items[fi])) {
                    return true;
                }
            }
        }
        /* See program_any_fn_all's identical enum arm: only `->b` is
         * meaningful for an enum. struct_emits_nothing is trivially false
         * for one (it reads only `->c`), so there is no skip to mirror. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (pred(d->b->items.items[m])) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* True if any native function involves a List[int] (a literal, a list-typed
 * param/return, or a comprehension-built list) — so the list storage + arena
 * are threaded. */
bool
program_has_native_lists(const cg_t *cg)
{
    return program_any_fn(cg, node_has_list_literal);
}

/* True if @p n's subtree involves an Array ANYWHERE — by RECORDED TYPE, not by
 * construction site, so a task that merely takes or returns one (its
 * annotation TYPE node records VELO_LT_ARRAY) still pulls cgarray.h in. The
 * node_has_native_string precedent, and for the same measured reason: latching
 * on the constructor alone leaves a parameter-only function emitting
 * `velo_cgarray *` with no declaration in scope. */
/* True if @p t (or, TRANSITIVELY, any element/value/key/ok-half type inside
 * it) is an array — `List[Array[F32]]` and `Array[F32] ! E` both answer true.
 * node_has_array below asks it of every recorded type
 * rather than testing `kind == VELO_LT_ARRAY` directly, because a task whose
 * ONLY array is a container element still emits velo_cgarray calls (the
 * per-element dup) and still needs cgarray.h in scope — the same measured
 * failure mode the node_has_native_string precedent records, one nesting
 * level down. Depth-bounded against a cyclic type graph. */
static bool
type_mentions_array(const struct velo_lang_type *t, int depth)
{
    if (t == NULL || depth > VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return false;
    }
    return t->kind == VELO_LT_ARRAY ||
           type_mentions_array(t->elem, depth + 1) ||
           type_mentions_array(t->key, depth + 1);
}

static velo_ast_visit_t
node_has_array_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (type_mentions_array(n->rtype, 0)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_array(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_array_visit, NULL);
}

bool
program_has_native_arrays(const cg_t *cg)
{
    return program_any_fn(cg, node_has_array);
}

/* True if @p n's subtree involves a native string ANYWHERE — by recorded type,
 * not just a literal: a `chr()`/`s[i]`/concat result or a `str` param/return
 * carries a string with no literal in sight, and all of them need the string
 * helpers + type emitted. A str annotation TYPE node also records CT_STRING, so
 * walking the whole declaration covers signatures too. */
static velo_ast_visit_t
node_has_native_string_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_STRING) {
        return VELO_AST_VISIT_STOP;
    }
    /* ANY node of static type CHAR latches the header: a char's helpers
     * (`velo_cgchar_is*`, the UTF-8 encode behind print/str/f-string of a
     * char, `velo_cg_cp_*`) live in cgobj.h beside the str runtime, and a
     * char-only program has no CT_STRING node. Keyed on the
     * TYPE, not on a call list, so a new char helper cannot reintroduce the
     * defect. Over-latching declares the strings header plus the arena (and, in
     * module mode, the fallible lowering); accepted for a char-typed node. */
    if (n->rtype != NULL && tsubst_resolve(n->rtype)->kind == VELO_LT_CHAR) {
        return VELO_AST_VISIT_STOP;
    }
    /* an optional record's family (emit_native_optional_typedefs) carries
     * str and arena-cell helpers */
    if (type_holds_optional_record(n->rtype)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_native_string(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_native_string_visit, NULL);
}

bool
program_has_native_strings(const cg_t *cg)
{
    return program_any_fn(cg, node_has_native_string);
}

/* True if @p n's subtree involves a per-shape heterogeneous TUPLE (by recorded
 * type — a literal, a tuple-typed local/param, a returned shape). */
static velo_ast_visit_t
node_has_native_tuple_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_TUPLE) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_native_tuple(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_native_tuple_visit, NULL);
}

/* Does the program mention a per-shape heterogeneous TUPLE anywhere? Its
 * `velo_cgtupN_new` bump-allocates, so the arena header is needed even when no
 * struct, list, str, set, dict or closure appears. */
bool
program_has_native_tuples(const cg_t *cg)
{
    /* `_all`, NOT the filtered walk: emit_native_tuple_typedefs applies no
     * filter — it collects from every TASK_DECL, every struct FIELD and every
     * method, and emits a `_new` that bump-allocates for each shape it finds.
     * A predicate with a NARROWER domain than the emitter it guards misses a
     * shape mentioned only inside a decl the filter drops (measured: a tuple
     * used solely in an unspawned async task emitted the typedef with no
     * include, `--emit-c` exiting 0). Over-latching costs a spare `#include`;
     * under-latching costs uncompilable C, which is the asymmetry
     * program_any_fn's own doc prescribes deciding on. */
    if (program_any_fn_all(cg, node_has_native_tuple)) {
        return true;
    }
    /* A RETURN type alone can be the only mention — a task returning a shape
     * whose positions never appear as an expression. That is exactly the case
     * an `@extern` with `Out[T]` parameters creates, since the shape is
     * DERIVED and written nowhere in the source. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        const struct velo_lang_type *rt = extern_velo_ret_type(d);
        if (rt != NULL && ctype_of_type(rt) == CT_TUPLE) {
            return true;
        }
    }
    return false;
}

/* True if @p n's subtree involves a native Set[int] (by recorded type — a set
 * literal, a set-typed variable/param, etc.). */
static velo_ast_visit_t
node_has_native_set_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_SET_I64 || ctype_of(n) == CT_SET_STR ||
        ctype_of(n) == CT_SET_STRUCT) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_native_set(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_native_set_visit, NULL);
}

bool
program_has_native_sets(const cg_t *cg)
{
    return program_any_fn(cg, node_has_native_set);
}

/* True if @p n's subtree involves a native Dict[str,int] (by recorded type). */
static velo_ast_visit_t
node_has_native_dict_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_DICT_SI) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_native_dict(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_native_dict_visit, NULL);
}

bool
program_has_native_dicts(const cg_t *cg)
{
    return program_any_fn(cg, node_has_native_dict);
}

/* True if @p n's subtree involves a native int-slot-keyed dict (by recorded
 * type) — CT_DICT_II or CT_DICT_STRUCT, which shares the velo_cgdict_ii
 * storage: BOTH must flip the cgobj prelude on, or a program whose only
 * container is a struct-keyed dict emits per-struct helpers over an unknown
 * type (a review-caught generated-C compile failure the keys()-bearing parity
 * case masked). */
static velo_ast_visit_t
node_has_native_dict_ii_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_DICT_II || ctype_of(n) == CT_DICT_STRUCT) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_native_dict_ii(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_native_dict_ii_visit, NULL);
}

bool
program_has_native_dicts_ii(const cg_t *cg)
{
    return program_any_fn(cg, node_has_native_dict_ii);
}

/* True if @p n's subtree contains a math builtin call. */
static velo_ast_visit_t
node_has_math_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_is_native_math(n)) {
        return VELO_AST_VISIT_STOP;
    }
    /* A float `**` lowers to C pow() and a float `//` to floor(); both (like
     * the math builtins) need <math.h>. */
    if (n->kind == VELO_AST_BINARY &&
        (n->op == VELO_TOK_STARSTAR || n->op == VELO_TOK_SLASHSLASH ||
         n->op == VELO_TOK_PERCENT) &&
        (ctype_of(n->a) == CT_FLOAT || ctype_of(n->b) == CT_FLOAT)) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_ASSIGN &&
        (n->op == VELO_TOK_STARSTAREQ || n->op == VELO_TOK_SLASHSLASHEQ ||
         n->op == VELO_TOK_PERCENTEQ) &&
        ctype_of(n->a) == CT_FLOAT) {
        return VELO_AST_VISIT_STOP; /* the compound twin of the float arm
                                       above */
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_math(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_math_visit, NULL);
}

bool
program_has_native_math(const cg_t *cg)
{
    return program_any_fn(cg, node_has_math);
}

/* True if @p n's subtree contains a value whose static type is FLOAT — see
 * native_has_floats' doc (codegen_internal.h) for why this over- approximates
 * rather than tracking only rendered floats. */
static velo_ast_visit_t
node_has_float_value_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (ctype_of(n) == CT_FLOAT) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_float_value(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_float_value_visit, NULL);
}

bool
program_has_native_floats(const cg_t *cg)
{
    return program_any_fn(cg, node_has_float_value);
}

/* True if @p n's subtree contains a `@flags` enum membership (`f in x`, an
 * enum-typed RHS) — its velo_cg_flags_in helper lives in cgrt.h, so the
 * include must be pulled in for a program that is otherwise infallible. */
static velo_ast_visit_t
node_has_flags_in_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_BINARY && n->op == VELO_TOK_KW_IN &&
        ctype_of(n->b) == CT_ENUM) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_flags_in(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_flags_in_visit, NULL);
}

/* One node of node_is_const_int_expr: an operand slot must hold a node. */
static void
const_int_expr_node(velo_ast_walk_t *w, const velo_ast_node_t *n, uintptr_t tag,
                    void *ctx)
{
    (void)tag;
    bool ok = n->kind == VELO_AST_INT;
    if (n->kind == VELO_AST_UNARY &&
        (n->op == VELO_TOK_MINUS || n->op == VELO_TOK_TILDE) && n->a != NULL) {
        velo_ast_walk_push(w, n->a, 0);
        ok = true;
    }
    if (n->kind == VELO_AST_BINARY &&
        (n->op == VELO_TOK_AMP || n->op == VELO_TOK_PIPE ||
         n->op == VELO_TOK_CARET || n->op == VELO_TOK_PLUS ||
         n->op == VELO_TOK_MINUS || n->op == VELO_TOK_STAR) &&
        n->a != NULL && n->b != NULL) {
        velo_ast_walk_push(w, n->a, 0);
        velo_ast_walk_push(w, n->b, 0);
        ok = true;
    }
    if (!ok) {
        *(bool *)ctx = false;
        velo_ast_walk_stop(w);
    }
}

/* True if @p n is a compile-time-constant int EXPRESSION, not just a bare
 * literal: GCC's own front end constant-folds
 * before `-Wtautological-compare` ever runs, so its check sees an
 * INTEGER_CST for `-4`, `~4`, or `(4 | 1)` exactly as it does for a plain
 * `4` — a predicate that only matched VELO_AST_INT missed every one of
 * those (measured: `(x & -4) == 5`, `(x & (4 | 1)) == 2`, `(x & ~4) == 5`
 * each still fired "bitwise comparison always evaluates to false" with the
 * literal-only version of this check). Recurses through unary `-`/`~` and
 * nested `& | ^ + - *` so a folded constant subexpression at any depth is
 * still recognised; `/ // %` are deliberately excluded (float `/` is not an
 * int op here, and the checked int ops are never a plain BINARY node this
 * predicate would see). */
static bool
node_is_const_int_expr(const velo_ast_node_t *n)
{
    bool ok = n != NULL;
    if (ok && velo_ast_walk(n, 0, const_int_expr_node, &ok)) {
        ok = false;
    }
    return ok;
}

/* True if @p n is itself `(x & C)` / `(x | C)` with a compile-time-constant
 * int EXPRESSION (not necessarily a bare literal — see node_is_const_int_expr)
 * as one of the bitwise op's own operands — the shape GCC's
 * `-Wtautological-compare` ("bitwise comparison") pattern-matches when it is
 * also an immediate operand of `==`/`!=` (named at both of this
 * predicate's call sites: the whole-program scan below and the comparison
 * emitter that wraps the matching side in velo_cgbitcmp_opaque). Checked
 * here rather than through XOR too: measured, GCC's check fires only for
 * `&`/`|`. Deliberately NOT widened to "any `&`/`|` binop regardless of a
 * constant operand" — that would also wrap a genuinely non-constant
 * `(x & y) == (x & y)`, which is a DIFFERENT, structural-duplicate shape of
 * the SAME `-Wtautological-compare` the self-comparison form uses to catch
 * an emitter bug that collapses two distinct identities onto one C
 * expression; this predicate must stay blind to that shape so the flag can
 * still catch it. */
bool
binop_is_literal_bitand_or(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_BINARY &&
           (n->op == VELO_TOK_AMP || n->op == VELO_TOK_PIPE) &&
           (node_is_const_int_expr(n->a) || node_is_const_int_expr(n->b));
}

/* True if @p n's subtree contains a `(x & C) == C2` / `(x | C) != C2`
 * comparison — velo_cgbitcmp_opaque (cgrt.h) is called to break
 * the pattern, so the include must be pulled in for a program that is
 * otherwise infallible, same as node_has_flags_in just above. */
static velo_ast_visit_t
node_has_bitcmp_guard_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_BINARY &&
        (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
        (binop_is_literal_bitand_or(n->a) ||
         binop_is_literal_bitand_or(n->b))) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_bitcmp_guard(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_bitcmp_guard_visit, NULL);
}

bool
program_has_bitcmp_guard(const cg_t *cg)
{
    return program_any_fn(cg, node_has_bitcmp_guard);
}

bool
program_has_flags_in(const cg_t *cg)
{
    return program_any_fn(cg, node_has_flags_in);
}

/* True if @p a and @p b are the SAME pure, side-effect-free source
 * expression: either the same identifier (an IDENT with equal
 * `text` — sound here because the two nodes are always the two operands of
 * ONE comparison, hence evaluated in the exact same scope at the exact same
 * point, so equal text can only mean the same binding, shadowing or not), or
 * a structurally identical literal/unary/bitwise-or-arithmetic expression
 * recursed the same way `node_is_const_int_expr` recurses for a CONSTANT
 * (the two are siblings on purpose: that one widens "is this a compile-time
 * constant", this one widens "are these two subtrees the same runtime
 * value" — `(x & y)` is not a constant to the former but IS the same value
 * on both sides of `(x & y) == (x & y)` to this one). Deliberately NARROW:
 * a CALL, an INDEX, an ATTR other than an enum member, or any kind not
 * listed below is conservatively NOT a match, even if a human would call
 * it "the same expression" — this is the predicate that decides whether to
 * defeat
 * `-Wtautological-compare`'s self-comparison check, and the whole point of
 * keeping that check fatal (tools/codegen_parity.cflags, H1) is that an
 * emitter bug collapsing two DIFFERENT source identities onto one C
 * variable must still be caught: a bug like that produces two IDENT nodes
 * with DIFFERENT `text` (or, for anything this predicate does not recurse
 * into, two nodes of a kind this always refuses), so it is invisible to this
 * predicate by construction and the resulting `v == v` stays a compile
 * error. See the call site (the self-comparison guard in the BINARY
 * comparison emitter) for why floats never reach this check at all. */
static bool
node_is_pure_dup(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    if (a == NULL || b == NULL || a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case VELO_AST_NONE:
        /* `(a == None) == (b == None)` is a self-comparison of two
         * `q == None` tests when both operands are the same `q`. */
        return true;
    case VELO_AST_IDENT:
    case VELO_AST_INT:
        /* Same lexeme text: an IDENT is the same binding (see this
         * function's own doc), an INT literal the same value. */
        return a->text_len == b->text_len &&
               memcmp(a->text, b->text, a->text_len) == 0;
    case VELO_AST_UNARY:
        return a->op == b->op &&
               (a->op == VELO_TOK_MINUS || a->op == VELO_TOK_TILDE) &&
               node_is_pure_dup(a->a, b->a);
    case VELO_AST_BINARY: {
        bool commutative = a->op == VELO_TOK_AMP || a->op == VELO_TOK_PIPE ||
                           a->op == VELO_TOK_CARET || a->op == VELO_TOK_PLUS ||
                           a->op == VELO_TOK_STAR || a->op == VELO_TOK_EQ ||
                           a->op == VELO_TOK_NE;
        /* A chain past CG_CHAIN_FLAT_MIN lowers to its own temps, never
         * the same C expression twice. */
        if (a->op != b->op || !(commutative || a->op == VELO_TOK_MINUS) ||
            velo_ast_spine_longer_than(a, CG_CHAIN_FLAT_MIN)) {
            return false;
        }
        if (node_is_pure_dup(a->a, b->a) && node_is_pure_dup(a->b, b->b)) {
            return true;
        }
        /* GCC's operand matching (operand_equal_p) treats a
         * commutative operator's operands as unordered, so `(a ^ b) == (b ^
         * a)` is the same self-comparison to -Wtautological-compare as `(a
         * ^ b) == (a ^ b)`. Match modulo commutativity at EVERY level (the
         * recursion carries it into nested operands), so the predicate is
         * never narrower than the compiler's notion of "the same value".
         * Still sound for the H1 purpose: a swapped match needs the same
         * identifiers on both sides, so an emitter collapse of two
         * DIFFERENT identities stays invisible to it. */
        return commutative && node_is_pure_dup(a->a, b->b) &&
               node_is_pure_dup(a->b, b->a);
    }
    case VELO_AST_ATTR:
        /* The same enum member `Color.GREEN` twice lowers to one C enum
         * constant on both sides, which clang (not gcc) reports as a
         * self-comparison. Same member of the same enum declaration, so two
         * DIFFERENT members stay invisible to this predicate. */
        return a->aux == VELO_AST_ATTR_ENUM_MEMBER &&
               b->aux == VELO_AST_ATTR_ENUM_MEMBER &&
               a->resolved_decl != NULL &&
               a->resolved_decl == b->resolved_decl &&
               a->text_len == b->text_len &&
               memcmp(a->text, b->text, a->text_len) == 0;
    default:
        return false;
    }
}

/* True for the ctypes a self-comparison guard may wrap in
 * velo_cgbitcmp_opaque — a plain int64_t slot (CT_INT/CT_BOOL, which cast
 * both ways with no change in value) or CT_ENUM (its C type is `enum
 * <sdecl>`, which converts to/from int64_t the same way). Every OTHER ctype
 * that can reach a native comparison's generic fallback is either a
 * pointer (CT_STRUCT and every by-ref container/handle type — passing one
 * through an int64_t parameter does not compile: measured, `-Wint-
 * conversion` fires on exactly that for a struct self-comparison) or
 * CT_FLOAT, which must never reach this guard at all (see
 * node_has_selfcmp_guard's own doc: GCC's check does not fire for a float
 * self-comparison in the first place, and folding would break the NaN
 * self-comparison idiom `f == f`). Named once so the SCAN
 * (node_has_selfcmp_guard / program_has_selfcmp_guard, which decides
 * whether to pull cgrt.h in) and the EMIT site (the comparison emitter's
 * own self-comparison arm) read the identical set of types rather than two
 * copies that could drift. */
static bool
ct_is_selfcmp_wrappable(cg_ctype_t t)
{
    return t == CT_INT || t == CT_BOOL || t == CT_ENUM;
}

/* True for the ctype whose self-comparison the guard wraps in the POINTER
 * identity velo_cgptrcmp_opaque (cgrt.h) instead: a struct is
 * pointer-represented, and its `a == a` / `a != a` (a struct without
 * `__eq__`: reference identity) is a raw C pointer compare that GCC flags
 * exactly like the int form. velo_cgbitcmp_opaque's int64_t parameter cannot
 * take it (`-Wint-conversion`), hence the sibling helper. Read by
 * binop_is_pure_selfcmp (the scan) and by the emitter's self-comparison arm
 * via binop_selfcmp_is_ptr, so the two cannot drift. */
static bool
ct_is_selfcmp_ptr(cg_ctype_t t)
{
    return t == CT_STRUCT;
}

bool
binop_selfcmp_is_ptr(const velo_ast_node_t *n)
{
    return n != NULL && ct_is_selfcmp_ptr(ctype_of(n->a));
}

/* True if @p n is ITSELF a self-comparison `e OP e` this guard may wrap:
 * a BINARY `==`/`!=`/`<`/`<=`/`>`/`>=` whose ctype is
 * wrappable (ct_is_selfcmp_wrappable) and whose two operands are the SAME
 * pure expression (node_is_pure_dup) — the general form of the bug class
 * `-Wtautological-compare` ("self-comparison always evaluates to
 * true/false") exists to catch, distinct from the bitwise-literal
 * shape above: here NEITHER side needs to be a literal, so `(x & y) == (x &
 * y)` matches this and not that. ONE predicate for the whole condition
 * (CLAUDE.md's "a condition read at two or more sites becomes
 * a named predicate"): the SCAN (node_has_selfcmp_guard,
 * program_has_selfcmp_guard — decides whether to pull cgrt.h in) and the
 * EMIT site (the comparison emitter's own self-comparison arm) both call
 * this rather than re-spelling the six-operator / wrappable-ctype /
 * pure-dup conjunction twice, which could otherwise drift silently apart
 * (a drift here would actually be loud — the emitter would try to wrap a
 * comparison the scan said didn't need cgrt.h, an undeclared
 * velo_cgbitcmp_opaque — but one copy is simpler than reasoning about that
 * every time either site changes). */
bool
binop_is_pure_selfcmp(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_BINARY &&
           (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE ||
            n->op == VELO_TOK_LT || n->op == VELO_TOK_LE ||
            n->op == VELO_TOK_GT || n->op == VELO_TOK_GE) &&
           (ct_is_selfcmp_wrappable(ctype_of(n->a)) ||
            ct_is_selfcmp_ptr(ctype_of(n->a))) &&
           node_is_pure_dup(n->a, n->b);
}

/* True if @p n's subtree contains a binop_is_pure_selfcmp match anywhere —
 * the emitter breaks the match with velo_cgbitcmp_opaque (cgrt.h), so the
 * include pull-in is identical to node_has_bitcmp_guard's. */
static velo_ast_visit_t
node_has_selfcmp_guard_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (binop_is_pure_selfcmp(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_selfcmp_guard(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_selfcmp_guard_visit, NULL);
}

bool
program_has_selfcmp_guard(const cg_t *cg)
{
    return program_any_fn(cg, node_has_selfcmp_guard);
}

/* True if @p n is a comparison (`==`/`!=`/`<`/`<=`/`>`/`>=`) between a `bool`
 * operand and an `int` one, in either order. The VM compares the bool as the
 * int 0/1; C does too, but GCC rejects the shape syntactically when the int
 * side is a constant outside what a boolean can compare against
 * (`-Werror=bool-compare`: `b < 7` "is always true"; a constant past the int
 * range adds `-Wtype-limits`) — and the check looks THROUGH an `(int64_t)` cast
 * when the bool operand is itself a comparison or a `!` (measured, gcc 15), so
 * a cast cannot serve. The emitter passes the bool operand through
 * velo_cgbitcmp_opaque (cgrt.h; the call widens it to int64_t and is invisible
 * to the front end's check, as for the bitwise guards). Every operand shape
 * takes the wrap (constant or runtime bool, literal or runtime int): the value
 * is unchanged, so narrowing it to "only when the int side is a literal" would
 * be a second rule to keep in step with GCC. ONE predicate, read by the SCAN
 * (node_has_boolcmp_guard / program_has_boolcmp_guard, which decides whether
 * cgrt.h is pulled in) and the EMIT site (the comparison emitter's bool/int arm
 * in codegen_expr_binary.c). */
bool
binop_is_bool_int_cmp(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_BINARY ||
        !(n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE ||
          n->op == VELO_TOK_LT || n->op == VELO_TOK_LE ||
          n->op == VELO_TOK_GT || n->op == VELO_TOK_GE)) {
        return false;
    }
    cg_ctype_t l = ctype_of(n->a);
    cg_ctype_t r = ctype_of(n->b);
    return (l == CT_BOOL && r == CT_INT) || (l == CT_INT && r == CT_BOOL);
}

/* True if @p n's subtree contains a binop_is_bool_int_cmp match anywhere —
 * the emitter wraps the bool side in velo_cgbitcmp_opaque (cgrt.h), so the
 * include pull-in is the same as node_has_bitcmp_guard's. */
static velo_ast_visit_t
node_has_boolcmp_guard_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (binop_is_bool_int_cmp(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_boolcmp_guard(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_boolcmp_guard_visit, NULL);
}

bool
program_has_boolcmp_guard(const cg_t *cg)
{
    return program_any_fn(cg, node_has_boolcmp_guard);
}

/* True if @p n holds a range VALUE — a non-CALL node typed range (a range-typed
 * variable, annotation, or index base), or a `range(...)` CALL passed as an
 * argument (`sum(range(n))`, `len(range(n))`), which is a value, never an
 * inlined loop. A bare `range(...)` CALL is otherwise excluded so a
 * `for i in range(...)` (which inlines its loop) does not trip this. */
static velo_ast_visit_t
node_has_range_value_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind != VELO_AST_CALL && n->rtype != NULL &&
        n->rtype->kind == VELO_LT_RANGE) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_CALL) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *a = n->items.items[i];
            if (a != NULL && a->kind == VELO_AST_CALL && a->rtype != NULL &&
                a->rtype->kind == VELO_LT_RANGE) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_range_value(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_range_value_visit, NULL);
}

bool
program_has_native_range(const cg_t *cg)
{
    return program_any_fn(cg, node_has_range_value);
}

/* True if @p n's subtree calls hash() on an int-represented scalar — the arm
 * that emits velo_lang_hash_i64 (int_ops.h). A str hash (velo_cghash_str) lives
 * in cgobj.h, forced by native_has_strings, so it is not counted here. */
static velo_ast_visit_t
node_has_scalar_hash_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_is(n, VELO_AST_CALL_BUILTIN_HASH) && n->items.count == 1 &&
        ctype_of(n->items.items[0]) != CT_STRING) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_scalar_hash(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_scalar_hash_visit, NULL);
}

bool
program_has_hash(const cg_t *cg)
{
    return program_any_fn(cg, node_has_scalar_hash);
}

/* True if @p n's subtree contains a format() call — needs
 * velo/lang/formatlang.h's three velo_cg_format_* wrappers. */
static velo_ast_visit_t
node_has_format_call_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_is(n, VELO_AST_CALL_BUILTIN_FORMAT)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_format_call(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_format_call_visit, NULL);
}

bool
program_has_format(const cg_t *cg)
{
    return program_any_fn(cg, node_has_format_call);
}

/* True if @p n's subtree contains a CHANNEL close (drives the program-wide
 * close-aware lowering latch). */
static velo_ast_visit_t
node_has_chan_close_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_chan_close(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_chan_close(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_chan_close_visit, NULL);
}

static velo_ast_visit_t
node_has_chan_mint_hold_visit(const velo_ast_node_t *n, void *ctx)
{
    const velo_ast_node_t *task = ctx;
    if (n->b == NULL || !chan_call_named(n->b, "Chan", 4)) {
        return VELO_AST_VISIT_DESCEND;
    }
    bool held = false;
    if (n->kind == VELO_AST_LET) {
        held = velo_lang_chan_binding_releases(task, n->text, n->text_len);
    } else if (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
               n->a != NULL && n->a->kind == VELO_AST_IDENT) {
        held =
            velo_lang_chan_binding_releases(task, n->a->text, n->a->text_len);
    }
    return held ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

bool
node_has_chan_mint_hold(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_TASK_DECL && n->b != NULL &&
           velo_ast_visit(n->b, node_has_chan_mint_hold_visit, (void *)n);
}

/* True if @p n's subtree contains a TOTAL `match`: its dead
 * fall-through edge emits velo_cgmatch_unreachable, which needs cgrt.h. */
static velo_ast_visit_t
node_has_total_match_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_MATCH && velo_ast_match_is_total(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_total_match(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_total_match_visit, NULL);
}

/* @ref node_is_reqchan_obligation_op (codegen_feature_internal.h). */
bool
node_is_reqchan_obligation_op(const velo_ast_node_t *n)
{
    return node_is_chan_reply(n) ||
           (chan_call_named(n, "recv", 4) && n->items.count == 1 &&
            node_chan_is_request(n->items.items[0]));
}

/* True if @p n's subtree contains a request-channel op (node_is_reqchan_op) —
 * drives the program-wide native_has_reqchan latch. */
static velo_ast_visit_t
node_has_reqchan_op_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_reqchan_op(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_reqchan_op(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_reqchan_op_visit, NULL);
}

/* True if @p n's subtree contains a fallible op (`/ // %`), which can fault on
 * a zero divisor and so needs the native error latch. */
static velo_ast_visit_t
node_has_fallible_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (node_is_chan_close(n)) {
        return VELO_AST_VISIT_STOP; /* double close; and it arms the closed-op
                                       faults */
    }
    if (node_is_reqchan_op(n)) {
        /* An ask faults on a closed channel or an unanswered call; a reply
         * with nothing owed, and a recv while one is, fault too. */
        return VELO_AST_VISIT_STOP;
    }
    if (chan_call_named(n, "Chan", 4) && n->items.count == 1) {
        const velo_ast_node_t *cap = n->items.items[0];
        if (cap->kind == VELO_AST_KWARG) {
            cap = cap->a;
        }
        if (cap->kind != VELO_AST_INT) {
            return VELO_AST_VISIT_STOP; /* a computed capacity is judged */
        }
    }
    if (n->kind == VELO_AST_BINARY &&
        (n->op == VELO_TOK_SLASH || n->op == VELO_TOK_SLASHSLASH ||
         n->op == VELO_TOK_PERCENT || n->op == VELO_TOK_STARSTAR ||
         n->op == VELO_TOK_SHL || n->op == VELO_TOK_SHR)) {
        return VELO_AST_VISIT_STOP; /* zero divisor / negative exponent / shift
                                       out of range */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN) ||
        (n->kind == VELO_AST_BINARY && n->op == VELO_TOK_STAR &&
         (ctype_of(n->a) == CT_STRING || ctype_of(n->b) == CT_STRING))) {
        return VELO_AST_VISIT_STOP; /* a repeat count past the length cap
                                       faults out of memory before it
                                       allocates, and the fault names the
                                       statement */
    }
    if (n->kind == VELO_AST_ASSIGN && n->op != VELO_TOK_ASSIGN) {
        cg_ctype_t sct = ctype_of(n->a);
        bool threads_err = false;
        if (cg_compound_checked_fn(n, sct, &threads_err) != NULL) {
            return VELO_AST_VISIT_STOP; /* `/= //= %= **=` latch
                                         * like `/ // % **`
                                         */
        }
    }
    if (n->kind == VELO_AST_INDEX || n->kind == VELO_AST_DEL) {
        return VELO_AST_VISIT_STOP; /* a list index can be out of range, a
                                       dict key missing */
    }
    if (n->rtype != NULL &&
        (ctype_of(n) == CT_SHARED || ctype_of(n) == CT_SERVED)) {
        return VELO_AST_VISIT_STOP; /* every shared-collection call threads
                                       velo__err (its mint can run out of
                                       memory, its writes fault) */
    }
    if (n->kind == VELO_AST_SLEEP) {
        return VELO_AST_VISIT_STOP; /* a duration outside 0..2^32-1 ms faults
                        (velo_cgsleep_ms threads velo__err at the
                        one native sleep site, emit_async_sleep_park) */
    }
    if (n->kind == VELO_AST_SLICE && velo_ast_tensor_slice_is_rows(n)) {
        return VELO_AST_VISIT_STOP; /* `t[lo:hi]` faults on a range
                        outside axis 0, unlike the CLAMPED string/list slice
                        below — `velo_cgarray_slice` threads velo__err for
                        exactly the reason the bracketed spelling's does. */
    }
    if (n->kind == VELO_AST_SLICE && n->items.count > 0) {
        return VELO_AST_VISIT_STOP; /* a STEP can be
                        dynamically zero, which faults, mirroring range()'s
                        check — like Array[F32] above, the callee
                        (velo_cgstr_slice_step / velo_cglist_i64_slice_step)
                        always threads velo__err, even for a step the checker
                        already proved nonzero. A step-less slice is unaffected:
                        it stays clamped and never faults, so it does not force
                        the latch. */
    }
    if (call_is_array_new(n)) {
        /* `Array[F32](n)` faults on a length outside 1..VELO_ARRAY_MAX_LEN,
         * and the FIXED spelling calls the same helper (which threads
         * velo__err) even though the checker has already proved its length.
         * Stated explicitly rather than left to the INDEX row above catching
         * the construction's bracket by accident: that would be true for the
         * wrong reason, and it would stop being true the moment the bracket
         * stops being an INDEX node. */
        return VELO_AST_VISIT_STOP;
    }
    if (velo_ast_call_is_from_le_bytes(n) || velo_ast_call_is_fs_read_into(n)) {
        return VELO_AST_VISIT_STOP; /* a length that is no whole number of
                        elements faults; read_into faults on a closed or
                        write-only File and a negative position */
    }
    if (n->kind == VELO_AST_ATTR && n->aux >= 0) {
        return VELO_AST_VISIT_STOP; /* a struct field read/write faults on a
                                       None receiver */
    }
    if (n->kind == VELO_AST_SPAWN) {
        return VELO_AST_VISIT_STOP; /* the nursery can REJECT a spawn (its child
                        array could not grow, or the registry is full), which
                        raises */
    }
    if (n->kind == VELO_AST_WITH &&
        (velo_ast_with_deadline(n) != NULL || n->items.count > 0)) {
        /* A `memory=` budget's open can fail too (out of memory recording
         * it), so can a `session=` (a closed session faults), and so can a
         * BOUNDED `with Domain(<deadline>)`: the duration is
         * validated at the open and a negative or > UINT32_MAX one RAISES,
         * exactly as the VM does. Directly analogous to the spawn row above — a
         * construct whose runtime check can fail — and it must be here rather
         * than inferred, because a bounded Domain does NOT imply a spawn: `with
         * Domain(50ms): print("x")` has no other fallible operation in it, so
         * without this row the emitted validation wrote to a `velo__err` the
         * program never declared and the C did not compile. Uncaught by
         * `--emit-c` (exit 0) and by examples_lower_natively (emission only).
         */
        return VELO_AST_VISIT_STOP;
    }
    /* A PROTOCOL method call faults on a None receiver, exactly as the struct
     * field read above does. The condition mirrors the emitter's `is_dispatch`
     * (a CALL whose callee is a non-module-member ATTR over a CT_PROTOCOL
     * receiver) rather than approximating it.
     *
     * This became reachable when a None gained a sum/protocol representation: a
     * None cgproto carries VELO_CGPROTO_NONE_TAG, so the dispatch helper's
     * switch lands on its `default:` arm — which faults ONLY in a program that
     * threads velo__err. Without this clause a program whose protocol methods
     * happen to touch no field (nothing else fallible in it) would silently
     * return the zero value where the VM raises "cannot call method on a None
     * value". A sum needs no such clause: it is matched, never dispatched on.
     */
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_ATTR &&
        n->a->aux != VELO_AST_ATTR_MODULE_MEMBER && n->a->a != NULL &&
        ctype_of(n->a->a) == CT_PROTOCOL) {
        return VELO_AST_VISIT_STOP;
    }
    /* A STRUCT method call faults on a None receiver: the method
     * prologue (emit_native_task_one) latches it, so the program must thread
     * velo__err. Same call-shape test as the protocol clause above, over a
     * CT_STRUCT receiver. */
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_ATTR &&
        n->a->aux != VELO_AST_ATTR_MODULE_MEMBER && n->a->a != NULL &&
        ctype_of(n->a->a) == CT_STRUCT) {
        return VELO_AST_VISIT_STOP;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_ORD) ||
        call_is(n, VELO_AST_CALL_BUILTIN_CHR) ||
        call_is(n, VELO_AST_CALL_BUILTIN_CHAR)) {
        return VELO_AST_VISIT_STOP; /* ord() needs a 1-char string; chr() a
                        0..255 code; char() a Unicode scalar value */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_FAULT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_EXIT)) {
        return VELO_AST_VISIT_STOP; /* `fault(msg)` is nothing but a fault; so
                                       is `exit()`, by the same edge */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_INVARIANT_FAULT)) {
        return VELO_AST_VISIT_STOP; /* it is NOTHING BUT a fault — this is
                        what threads the fault edge
                        through the task holding a spliced mutation check */
    }
    if (n->kind == VELO_AST_CALL) {
        /* A call with an `Array[U8]` ARGUMENT can FAULT: the
         * `@extern` marshalling wrapper refuses a strided view rather than
         * degrading to an empty buffer, and without a fault edge here the
         * latch would be set while the statement carried on -- the
         * invariant-fault arm's reason above, stated structurally.
         *
         * KEYED ON THE ARGUMENT'S RECORDED TYPE, not on the callee being an
         * `@extern` with a buffer parameter, because this walk has no `cg` and
         * so cannot resolve a callee at all. That is deliberately
         * CONSERVATIVE: it also marks `str(bytes)`, whose VM arm can fail on
         * OOM anyway, and a user task taking an `Array[U8]`, which does not
         * lower today (the T3 crossing fence). The cost of over-answering is
         * one redundant `*velo__err` test per such statement; the cost of
         * under-answering is a task running past a refused call. */
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arg = n->items.items[i];
            if (arg != NULL && arg->rtype != NULL &&
                arg->rtype->kind == VELO_LT_ARRAY &&
                arg->rtype->dtype == VELO_DTYPE_U8) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_CHARS)) {
        return VELO_AST_VISIT_STOP; /* a literal-receiver chars() can fault only
                        on OOM (compile-validated); conservative either way */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_BYTES)) {
        return VELO_AST_VISIT_STOP; /* bytes(List[int]) FAULTS on an element
                        outside 0..255 (DEC-B-12); the Array[U8]
                        form is already marked by the Array-argument clause
                        above — conservative either way. decode()'s failure is a
                        UNION value, not a fault, and encode()/hex() cannot
                        fail, so none of those three is listed. */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_INDEX) ||
        call_is(n, VELO_AST_CALL_BUILTIN_RINDEX) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LJUST) ||
        call_is(n, VELO_AST_CALL_BUILTIN_RJUST) ||
        call_is(n, VELO_AST_CALL_BUILTIN_CENTER) ||
        call_is(n, VELO_AST_CALL_BUILTIN_ZFILL)) {
        return VELO_AST_VISIT_STOP; /* a miss (index), a fill that is not one
                                       character (justify) or a width past
                                       the length cap (justify, zfill: out
                                       of memory before it allocates)
                                       faults, naming the statement */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_REPLACE)) {
        return VELO_AST_VISIT_STOP; /* a runtime empty `old` faults, split()'s
                        rule (DEC-533-7); the checker catches a literal one */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SPLIT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_RSPLIT)) {
        return VELO_AST_VISIT_STOP; /* a non-literal separator can still be
                        empty at runtime (the checker only catches a LITERAL
                        empty sep), which faults — VELO_AST_CALL_BUILTIN_SPLIT's
                        doc comment. splitlines() has no
                        argument to be bad, so it stays out of this list. */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_POP) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_INDEX) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REMOVE) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SET_REMOVE) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SET_DISCARD) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SET_POP) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_POP) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_POPITEM) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SET_BULK) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_BULK)) {
        return VELO_AST_VISIT_STOP; /* pop() faults on an empty list; remove()
                        on a missing element; the Set algebra and the Dict
                        merge on a struct key's __eq__ / __hash__; a set's
                        pop() and popitem() on an empty one, a dict's pop() on
                        a miss, discard() on a struct element's __hash__ */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_RANGE) && !range_step_pos_literal(n)) {
        return VELO_AST_VISIT_STOP; /* a non-positive-literal step can be zero
                                       -> faults */
    }
    if (call_name_is(n, "stdin", 5) || call_name_is(n, "stdout", 6) ||
        call_name_is(n, "stderr", 6) || call_name_is(n, "pipe", 4) ||
        call_name_is(n, "pipe_writer", 11) || call_name_is(n, "set_stdin", 9) ||
        call_name_is(n, "set_stdout", 10) ||
        call_name_is(n, "set_stderr", 10)) {
        return VELO_AST_VISIT_STOP; /* handle allocation can fault (OOM),
                                     * matching nat_stdin; a slot refuses a
                                     * File of the wrong direction */
    }
    if (call_name_is(n, "open", 4)) {
        return VELO_AST_VISIT_STOP; /* a bad mode or a failed open faults,
                                     * matching the oracle
                                     */
    }
    if (call_name_is(n, "write", 5)) {
        return VELO_AST_VISIT_STOP; /* a failed drain (ENOSPC, closed pipe)
                        faults, matching the VM's VELO_OP_IO_WRITE "write error"
                        — a native write that reports success on a failed write
                        is data loss. By name, like open above: the DECISION
                        site (call_is_unshadowed) stays shadow-aware. */
    }
    if (call_name_is(n, "read", 4) || call_name_is(n, "readline", 8) ||
        call_name_is(n, "lines", 5)) {
        return VELO_AST_VISIT_STOP; /* a read ERROR (e.g. reading a directory,
                        EISDIR) faults, matching the VM's VELO_OP_IO_READ "read
                        error"; an EOF is not an error (drive_blocking returns
                        DONE), so a normal stdin/file read to EOF stays
                        fault-free. Same twin as write above. */
    }
    if ((n->kind == VELO_AST_FOR || n->kind == VELO_AST_COMPREHENSION) &&
        (n->kind == VELO_AST_FOR ? n->b : n->c) != NULL &&
        ctype_of(n->kind == VELO_AST_FOR ? n->b : n->c) == CT_FILE) {
        return VELO_AST_VISIT_STOP; /* `for line in f` (ITER-FILE,
                        DEC-ITER-4): the loop's OWN internal readline() can
                        fault on a read error, even though no
                        `read`/`readline`/`lines` call node appears in this
                        program's source — the row above catches an explicit
                        call, this one the FOR/ COMPREHENSION construct's
                        implicit one, matching the VM's FOR_ITER FILE arm. A
                        comprehension's iterable is `n->c` (a FOR's is `n->b`) —
                        the same split binding_ctype's CT_FILE arm reads, kept
                        in step here so a future native comprehension widening
                        (currently declined: native_comprehension_ok reads
                        coop_for_iter_ctype_ok, which CT_FILE deliberately
                        is not in) is not missed by this row alone. */
    }
    if ((n->kind == VELO_AST_FOR || n->kind == VELO_AST_COMPREHENSION) &&
        (n->kind == VELO_AST_FOR ? n->b : n->c) != NULL &&
        cg_iter_changed_fault(
            ctype_of(n->kind == VELO_AST_FOR ? n->b : n->c)) != NULL) {
        return VELO_AST_VISIT_STOP; /* a step over a Dict / Set faults when
                        the collection changed size since the loop began */
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_FORMAT)) {
        return VELO_AST_VISIT_STOP; /* a malformed spec, an unsupported
                        (slice-2) feature, or a type-vs-value mismatch faults
                        (formatlang.h) */
    }
    if ((call_is(n, VELO_AST_CALL_BUILTIN_INT) ||
         call_is(n, VELO_AST_CALL_BUILTIN_FLOAT)) &&
        n->items.count == 1 && ctype_of(n->items.items[0]) == CT_STRING) {
        return VELO_AST_VISIT_STOP; /* int()/float() of a string can fail to
                                       parse */
    }
    if ((call_is(n, VELO_AST_CALL_BUILTIN_INT) ||
         call_is(n, VELO_AST_CALL_BUILTIN_ROUND)) &&
        n->items.count == 1 && ctype_of(n->items.items[0]) == CT_FLOAT) {
        return VELO_AST_VISIT_STOP; /* int(<float>) / round(<float>): a nan, inf
                        or |x| >= 2^63 faults (velo_cgf2i / velo_cgfround,
                        DEC-548-2) -- those arms in codegen_expr_builtin.c
                        name velo__err; of an int-like both are a plain cast */
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_fallible(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_fallible_visit, NULL);
}

/* True if any native task body contains a fallible op (so the backend threads a
 * `velo_error_code_t *velo__err` latch; a fault-free program threads none). A
 * native program has no methods, so scanning task bodies is complete. */
bool
program_has_fallible(const cg_t *cg)
{
    if (program_any_fn(cg, node_has_fallible)) {
        return true;
    }
    /* The sync-call-to-async shape spawns with NO SPAWN node — its implicit
     * nursery_reserve can reject exactly like the explicit spawn the pure
     * walk counts above, so it needs the latch too. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL &&
            task_has_async_call_any(cg, d->mod_id, d)) {
            return true;
        }
    }
    return false;
}

/* Does @p n contain a CALL that resolves to a runtime= `@extern` of the
 * given class (@p want; VELO_LANG_EXTERN_RT_INLINE = EITHER non-inline
 * kind)? cg-aware, unlike node_has_fallible: the callee must resolve to
 * its DECLARATION (the runtime class lives on the decl's meta, and a
 * textual match is the classification bug decl-based spawn resolution
 * exists to prevent). Drives two latches: fallible (either kind — a
 * dispatch can fail, so the calling body threads velo__err) and futures
 * (complex only — the wrapper mints from the pool the await park
 * recycles into). */
typedef struct {
    const cg_t *cg;
    uint16_t mod;
    int want;
} node_calls_runtime_extern_q_t;

/* A `want` of the scan below: any C-function `@extern` a World refuses (not
 * a coroutine, not contained=True), whatever its runtime class. */
#define EXTERN_SCAN_REFUSABLE (-1)

static velo_ast_visit_t
node_calls_runtime_extern_visit(const velo_ast_node_t *n, void *ctx)
{
    const cg_t *cg = ((node_calls_runtime_extern_q_t *)ctx)->cg;
    uint16_t mod = ((node_calls_runtime_extern_q_t *)ctx)->mod;
    int want = ((node_calls_runtime_extern_q_t *)ctx)->want;
    if (n->kind == VELO_AST_CALL) {
        const velo_ast_node_t *decl = callee_task_decl(cg, mod, n);
        velo_lang_meta_extern_t ext;
        if (want == EXTERN_SCAN_REFUSABLE) {
            if (decl != NULL && decl->b == NULL &&
                velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
                !ext.coroutine && !ext.contained) {
                return VELO_AST_VISIT_STOP;
            }
            return VELO_AST_VISIT_DESCEND;
        }
        if (decl != NULL && decl->b == NULL &&
            velo_lang_meta_extern(decl, &ext, NULL) == VELO_SUCCESS &&
            ext.runtime != VELO_LANG_EXTERN_RT_INLINE &&
            (want == VELO_LANG_EXTERN_RT_INLINE || (int)ext.runtime == want)) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_calls_runtime_extern(const cg_t *cg, uint16_t mod,
                          const velo_ast_node_t *n, int want)
{
    node_calls_runtime_extern_q_t q = {cg, mod, want};
    return velo_ast_visit(n, node_calls_runtime_extern_visit, &q);
}

/* program_calls_runtime_extern_kind's decl_has_feature_ctx trampoline and
 * bundled context: node_calls_runtime_extern needs @p cg and a per-DECL
 * module id (@c mod_id varies across a merged program's decls) beside the
 * @p want it is scanning for, so all three ride in @p ctx rather than one
 * being fixed for the whole program scan. */
struct runtime_extern_scan_ctx {
    const cg_t *cg;
    uint16_t mod;
    int want;
};

static bool
node_calls_runtime_extern_ctx(const velo_ast_node_t *node, const void *ctx)
{
    const struct runtime_extern_scan_ctx *c = ctx;
    return node_calls_runtime_extern(c->cg, c->mod, node, c->want);
}

/* Any CALL to a noreturn extern in an emitted body (the fallible-latch
 * disjunct). Walks TASK bodies AND struct METHOD containers — the same
 * two body sources program_any_fn visits (a method calling a noreturn
 * needs velo__err in scope exactly as a task does; missing the method
 * container here would be the uncompilable-C-behind-green-emit class).
 *
 * Routed through decl_has_feature_ctx (which also picks up each TASK's own
 * parameter defaults and each STRUCT/ENUM's own field defaults). AUDITED for a
 * decl-level default and found NOT reproducible via a parameter OR a
 * struct-field default: a `runtime="complex"` extern call in ANY non-statement/
 * non-binding position -- which is what a default value expression is -- is
 * declined outright by native_expr_ok's own COMPLEX-extern-position check
 * (codegen_gate.c), and a `runtime="noreturn"` extern's return type is pinned
 * to `None` by the checker, which cannot satisfy any non-`None`-typed default
 * slot. A future change to EITHER blocking check (loosening the position gate,
 * or making some type None-compatible) could silently reopen this class, so
 * routing through the walker means neither check moving again needs this
 * predicate re-audited by hand. */
static bool
program_calls_runtime_extern_kind(const cg_t *cg, int want)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL && d->kind != VELO_AST_STRUCT_DECL &&
            d->kind != VELO_AST_ENUM_DECL) {
            continue;
        }
        struct runtime_extern_scan_ctx ctx = {cg, d->mod_id, want};
        if (decl_has_feature_ctx(d, node_calls_runtime_extern_ctx, &ctx)) {
            return true;
        }
    }
    return false;
}

bool
program_calls_runtime_extern(const cg_t *cg)
{
    /* EITHER kind (the fallible latch). */
    return program_calls_runtime_extern_kind(cg, VELO_LANG_EXTERN_RT_INLINE);
}

/* A call anywhere to an `@extern` a World refuses (the fallible latch: the
 * call faults its caller in a World, DEC-TEST-36 (a); and simlang.h's
 * include). */
bool
program_calls_refusable_extern(const cg_t *cg)
{
    return program_calls_runtime_extern_kind(cg, EXTERN_SCAN_REFUSABLE);
}

/* A COMPLEX call anywhere (the futures latch + the cpx wrapper gate). */
bool
program_calls_complex_extern(const cg_t *cg)
{
    return program_calls_runtime_extern_kind(cg, VELO_LANG_EXTERN_RT_COMPLEX);
}

/* Any runtime= extern DECLARATION at all — noreturn OR complex (the
 * dispatch wrappers + the extern_pool.h include; called or not — an
 * unused static wrapper is a non-fatal warning, emit_extern_wrappers'
 * own posture). */
bool
program_declares_runtime_extern(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        velo_lang_meta_extern_t ext;
        if (d->kind == VELO_AST_TASK_DECL && d->b == NULL &&
            velo_lang_meta_extern(d, &ext, NULL) == VELO_SUCCESS &&
            ext.runtime != VELO_LANG_EXTERN_RT_INLINE) {
            return true;
        }
    }
    return false;
}

/* True if @p n contains a CALL anywhere (a call may have a side effect). */
static velo_ast_visit_t
node_has_call_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_CALL) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_call(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_call_visit, NULL);
}

/* A comparison chain (VELO_AST_CHAIN) is native when the checker linked it
 * and every operand and every link is: lower_expr_chain evaluates each
 * referenced operand once, in source order, and each link over those
 * values, so no other shape condition applies. */
bool
chain_native_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (!velo_ast_chain_linked(n)) {
        return CG_DECLINE(n, "a comparison chain the checker did not link");
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (!native_expr_ok(cg, mod, n->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* True if @p n is a call to the print() builtin (an IDENT callee named
 * "print") that no user task shadows.
 *
 * ONE shadow test, not two: call_is_unshadowed already answers it from the
 * checker's recorded call kind, so a trailing `callee_task_decl(...) == NULL`
 * would be dead — same question, same answer, a second lookup.
 */
bool
call_is_print(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    (void)cg;
    (void)mod;
    if (!call_is_unshadowed(n, "print", 5)) {
        return false;
    }
    /* SHADOWING IS PART OF THE TEST. The checker (check_call) and the VM
     * compiler both stop treating the name as the builtin once a user task
     * declares it; a backend matching on the bare name emitted the runtime
     * print where the VM called the user's task — a silent DIVERGENCE, measured
     * as `native='7\n5' vm='5'` on a program whose emitted C defined
     * velo_user_print and never called it. Asking here, rather than at each
     * call site, is what keeps the five decision sites correct without anyone
     * remembering. */
    return true;
}

/* `set_priority(band)` — the running task re-banding itself. A special form
 * rather than a user task or a native, because it acts on the task header,
 * which no native ever sees.
 *
 * SHADOWING IS PART OF THE TEST, not a caller's afterthought. The checker
 * (check_call) and the VM compiler both refuse to treat the name as the builtin
 * when a user task declares it, and a backend that matched on the bare name
 * would emit the runtime call where the VM calls the user's task — a silent
 * DIVERGENCE, which is this project's costliest defect class and one no test
 * can see. Taking @p cg / @p mod here is what makes both consumers (the gate
 * and the emitter) correct by construction rather than by remembering. */
bool
call_is_set_priority(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (!call_is_unshadowed(n, "set_priority", 12)) {
        return false;
    }
    return true; /* the shadow question is settled above */
}

/* Does @p n's subtree contain a `set_priority(...)` call? Mirrors
 * node_has_print: a whole-task property that the statement gate cannot see. */
static velo_ast_visit_t
node_has_set_priority_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    /* Resolved, not by bare name: a user task / struct constructor named
     * `set_priority` is not the builtin and needs no run_fn header (the same
     * exclusion the lowering arm asks). */
    if (call_is_unshadowed(n, "set_priority", 12)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

bool
node_has_set_priority(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_set_priority_visit, NULL);
}

/* @ref await_is_fault_view (codegen_feature_internal.h). */
bool
await_is_fault_view(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_AWAIT && n->text != NULL;
}

/* @ref case_is_fault_view (codegen_feature_internal.h). */
bool
case_is_fault_view(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CASE && n->c != NULL;
}

/* Does @p n's subtree hold an `await h ! TaskFault`, in an await or a select
 * arm? */
static velo_ast_visit_t
node_has_fault_view_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return await_is_fault_view(n) || case_is_fault_view(n)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

bool
node_has_fault_view(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_fault_view_visit, NULL);
}

/* A view anywhere but the whole right side of a plain binding (`r = await h
 * ! TaskFault`, `mut r = await h ! TaskFault`) stops the walk: the binding's
 * await park is the one emitter that lowers it. */
static velo_ast_visit_t
node_has_misplaced_fault_view_visit(const velo_ast_node_t *n, void *ctx)
{
    bool binds = (n->kind == VELO_AST_LET ||
                  (n->kind == VELO_AST_ASSIGN && n->op == VELO_TOK_ASSIGN &&
                   n->a != NULL && n->a->kind == VELO_AST_IDENT)) &&
                 await_is_fault_view(n->b);
    if (binds) {
        return n->b->a != NULL &&
                       velo_ast_visit(n->b->a,
                                      node_has_misplaced_fault_view_visit, ctx)
                   ? VELO_AST_VISIT_STOP
                   : VELO_AST_VISIT_SKIP;
    }
    return await_is_fault_view(n) ? VELO_AST_VISIT_STOP
                                  : VELO_AST_VISIT_DESCEND;
}

bool
node_has_misplaced_fault_view(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_misplaced_fault_view_visit, NULL);
}

static velo_ast_visit_t
node_has_print_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_name_is(n, "print", 5)) {
        return VELO_AST_VISIT_STOP; /* by NAME: see call_named */
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_print(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_print_visit, NULL);
}

/* A `str(x)` whose argument is a List / Set / Dict / Tuple (or a
 * pointer-payload optional of one) or a sum: the shape str_render_shape admits.
 * By NAME like node_has_print: an over-approximation costs a `static inline`
 * helper. */
static velo_ast_visit_t
node_has_str_render_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_name_is(n, "str", 3) && n->items.count == 1 &&
        str_render_shape(n->items.items[0]->rtype)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_str_render(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_str_render_visit, NULL);
}

bool
program_has_str_render(const cg_t *cg)
{
    return program_any_fn(cg, node_has_str_render);
}

/* Can @p n reach cg_str_lit with more than VELO_CG_STR_LIT_MAX bytes? A str
 * or bytes literal (which decodes to at most its source text's length), or
 * a task's `__name__` / `__doc__` (an unresolved one counts). */
static velo_ast_visit_t
node_has_long_literal_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    bool lit = (n->kind == VELO_AST_STRING || n->kind == VELO_AST_BYTES) &&
               n->text_len > VELO_CG_STR_LIT_MAX;
    const velo_ast_node_t *t =
        n->kind == VELO_AST_ATTR && n->a != NULL ? n->a->resolved_decl : NULL;
    bool refl = n->kind == VELO_AST_ATTR &&
                (n->aux == VELO_AST_REFLECT_NAME ||
                 n->aux == VELO_AST_REFLECT_DESCRIPTION) &&
                (t == NULL || t->text_len > VELO_CG_STR_LIT_MAX ||
                 t->doc_len > VELO_CG_STR_LIT_MAX);
    return lit || refl ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

bool
program_has_long_literal(const cg_t *cg)
{
    return velo_ast_visit(cg->prog, node_has_long_literal_visit, NULL);
}

bool
program_has_print(const cg_t *cg)
{
    return program_any_fn(cg, node_has_print);
}

/* True if @p n's subtree contains a `print(…, file=f)` call — a print with a
 * `file` keyword argument. Gates the velo_cg_put byte sink. */
static velo_ast_visit_t
node_has_print_file_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    /* By NAME, like node_has_print: a walk asks "could this subtree contain
     * the form?" for a whole-program decision (does anything print to a File),
     * where a shadowed name costs an over-approximation and never a wrong
     * emission. The DECISION sites use the shadow-aware call_is_print. */
    if (call_name_is(n, "print", 5)) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *a = n->items.items[i];
            if (a->kind == VELO_AST_KWARG && a->text_len == 4 &&
                memcmp(a->text, "file", 4) == 0) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_print_file(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_print_file_visit, NULL);
}

bool
program_has_print_file(const cg_t *cg)
{
    return program_any_fn(cg, node_has_print_file);
}

/* Contract in codegen_feature_internal.h. */
bool
program_has_generator(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->is_generator) {
            return true;
        }
        /* Enum methods too, mirroring the emission loop (the checker
         * refuses an enum generator method today). */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (d->b->items.items[m]->is_generator) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* A print() STATEMENT is native when every positional argument is a renderable
 * value (scalar / string / list / dict / set / struct), plus the keywords
 * `file=` (a File), `sep=` and `end=` (a str each) and `flush=` (a bool), each
 * at most once. Each argument is lifted to a temp first (single evaluation),
 * then the line renders through the shared walker (velo/lang/render.h) by the
 * argument's descriptor -- to the program's print stream, or to the File via
 * velo_cg_put, in one write. print is native only as a statement (it returns
 * None; a print in expression position falls the whole program to the boxed
 * backend). */

bool
print_args_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *a = n->items.items[i];
        if (a->kind == VELO_AST_KWARG) {
            if (a->text_len == 4 && memcmp(a->text, "file", 4) == 0 &&
                a->a != NULL && ctype_of(a->a) == CT_FILE &&
                native_expr_ok(cg, mod, a->a)) {
                continue;
            }
            if (((a->text_len == 3 && memcmp(a->text, "sep", 3) == 0) ||
                 (a->text_len == 3 && memcmp(a->text, "end", 3) == 0)) &&
                a->a != NULL && ctype_of(a->a) == CT_STRING &&
                native_expr_ok(cg, mod, a->a)) {
                continue;
            }
            if (a->text_len == 5 && memcmp(a->text, "flush", 5) == 0 &&
                a->a != NULL && ctype_of(a->a) == CT_BOOL &&
                native_expr_ok(cg, mod, a->a)) {
                continue;
            }
            return false;
        }
        if (a->kind == VELO_AST_NONE) {
            continue; /* rendered as "None" directly */
        }
        if (!native_expr_ok(cg, mod, a)) {
            return false;
        }
        if (!render_type_ok(cg, ctype_of(a), a->rtype, a)) {
            return false;
        }
    }
    return true;
}

/* True if @p n is a call to a File-I/O builtin by @p name (an IDENT callee). */
static bool
call_name_is(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    return n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT && n->a->text_len == len &&
           memcmp(n->a->text, name, len) == 0;
}

/* `call_name_is` HONOURING A USER TASK OF THE SAME NAME.
 *
 * velo lets a user task shadow a builtin — the VM has always resolved it that
 * way (compiler.c's `ushadow`), and this backend matched on the NAME alone.
 *
 * NOT merely an over-decline. A name-only match gives, for
 * `task write(f: File, s: str) -> int` beside a
 * real `open`, native `3` against VM `13` — a SILENT MISCOMPILE, the costliest
 * class this project records. `task stdin() -> int` and a shadowed
 * `open`/`read`/`close` give uncompilable C. It degrades to a harmless
 * decline only when the shadow's ARGUMENT SHAPE happens to disagree with the
 * builtin's.
 *
 * Ask this, not call_name_is, wherever a BUILTIN arm is being selected.
 *
 * The shadow question is answered by the CHECKER's recorded call kind, not by
 * a name lookup here: with a shadow present the checker skips every builtin
 * arm, forces the native slot to -1, and records VELO_AST_CALL_USER_TASK. The
 * chan family already spells the guard this way (node_is_chan_close and its
 * siblings), and its comment says why. A second lookup would also cost: a
 * find_task_by_name scan measured +5.9% emitter wall time over the corpus,
 * against +0 for reading the tag — and it would be a second opinion able to
 * drift from the checker's.
 *
 * The bare call_name_is survives for the FEATURE LATCHES — call_is_io,
 * node_has_print, node_has_set_priority, node_has_fallible's `open` and
 * node_has_print_file — recursive subtree scans with no module in scope, which
 * decide only whether a program mentions a facility at all. Over-reporting
 * there costs a spare `#include` or an unused `velo__err` latch, never a wrong
 * lowering, because the arms that SELECT one all ask this instead. (The first
 * version of this comment named three of the five; the census is the point, so
 * it is written out.)
 *
 * NO `!n->flag` HERE, unlike the VM's ushadow, and the difference is not an
 * oversight. That flag marks a METHOD the checker rewrote to free-call form
 * (`s.upper()` -> `upper(s)`), which must never be shadowed — but every
 * method-capable builtin already carries a recorded CALL KIND and is selected
 * through call_is, not by name, so no such name reaches here. If a
 * method-capable name is ever added to the name-scanned set, this needs
 * `!n->flag` too; the VM's comment says why.
 *
 * `ctype_of(n->a) != CT_FUNC` closes the residue `!call_is_
 * user_task` leaves open: a LOCAL/param/global holding a function VALUE,
 * e.g. `open: (int) -> int = lambda v: v - 1; open(9)`. The checker resolves
 * such a callee through `sym_find` before it ever reaches a builtin arm
 * (typecheck.c's `check_call`), and never tags the CALL's `aux`
 * VELO_AST_CALL_USER_TASK for it (that tag is reserved for a real declared
 * task, stamped only where a task call is actually bound) — so
 * `call_is_user_task` alone answers false and the bare name test would win,
 * an OVER-DECLINE across the whole call_is_unshadowed family
 * (`tools/parity.sh`: EMIT DECLINED, exit 3, for `open`/`stdin`/`lines`/
 * `read`/`readline`/`write`/`connect`/`sock_read`/`sock_port`/`sock_send`/
 * `sock_write`/`print`, and an accidental — not structural — PARITY ok for
 * `listen`/`set_priority` only because their own emission chokepoints happen
 * to test `ctype_of(callee) == CT_FUNC` before ever reaching this predicate).
 * The SAME resolution stamps the callee IDENT's `rtype` to TY_FUNC
 * (`record_node_type(tc, callee, csym->ty)`, the ONLY site that does so for a
 * callee IDENT), and no genuine builtin callee is ever `check_expr`'d, so its
 * `rtype` stays NULL and `ctype_of` reads CT_OTHER — reading it back is a
 * resolution through the checker's own stamp, not a second bare-name guess.
 * `chan_call_named` and `socket_call_named` carried the identical hole and
 * got the identical fix in the same commit. */
bool
call_is_unshadowed(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    /* A user declaration of the same name is NOT the builtin: a task (flat or
     * dotted), and a struct CONSTRUCTOR (a struct named `set_priority` /
     * `print` / `open`, or `from m import Pair as set_priority`) which
     * `!call_is_user_task` never saw -- natively the name lowered as the
     * builtin while the VM constructed the struct. */
    return call_name_is(n, name, len) && !call_is_user_decl(n) &&
           ctype_of(n->a) != CT_FUNC;
}

/* True if @p n is a call to a File-I/O builtin (mints or drives a File).
 *
 * NAME-based deliberately, unlike the selection arms: this is a FEATURE LATCH
 * (it decides whether the program mentions files at all) and has no module in
 * scope to resolve a shadow against. Over-reporting costs a spare `#include`;
 * it can never pick a wrong lowering, because the arms that DO pick one ask
 * builtin_call_is. */
static bool
call_is_io(const velo_ast_node_t *n)
{
    return call_name_is(n, "stdin", 5) || call_name_is(n, "open", 4) ||
           call_name_is(n, "lines", 5) || call_name_is(n, "read", 4) ||
           call_name_is(n, "readline", 8) || call_name_is(n, "write", 5) ||
           call_name_is(n, "stdout", 6) || call_name_is(n, "stderr", 6) ||
           call_name_is(n, "pipe", 4) || call_name_is(n, "pipe_writer", 11) ||
           call_name_is(n, "set_stdin", 9) ||
           call_name_is(n, "set_stdout", 10) ||
           call_name_is(n, "set_stderr", 10);
}

static velo_ast_visit_t
node_has_io_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_is_io(n)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_io(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_io_visit, NULL);
}

bool
program_has_files(const cg_t *cg)
{
    return program_any_fn(cg, node_has_io);
}

static velo_ast_visit_t
node_has_open_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (call_name_is(n, "open", 4)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_open(const velo_ast_node_t *n)
{
    return velo_ast_visit(n, node_has_open_visit, NULL);
}

bool
program_has_open(const cg_t *cg)
{
    return program_any_fn(cg, node_has_open);
}

/* The program is native only if every declaration qualifies: each task is
 * native (so calls between them are all native), each struct lowers natively,
 * and `main` exists and returns a scalar (the host driver reads a scalar result
 * off the task struct — a struct-returning main falls the program to boxed).
 * Any non-native type anywhere uses the boxed backend. */
/* True if any task OR struct method in the program is async (uses sleep /
 * Domain / spawn). The method arm is load-bearing, not symmetry: an async
 * METHOD emits velo_task_sleep_ms and friends exactly as a task does, and a
 * walk that saw only TASK_DECLs left velo/timer.h out of the includes while a
 * method body called into it — uncompilable C. */
bool
program_has_async(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && task_is_async(cg, d)) {
            return true;
        }
        /* An enum method is subject to the same rule — kept as
         * a documented residue, not a live path today: the checker refuses
         * a suspending enum method body outright, so
         * task_is_async(cg, md) is always false for one currently. Widened
         * anyway so this walk does not silently stop meaning what its own
         * comment says the moment that checker restriction is ever lifted. */
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (task_is_async(cg, d->b->items.items[m])) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* True if @p node's subtree uses a Socket — a socket builtin call, or a value
 * of type CT_SOCKET. Such a program threads a socket pool + fd-park machinery.
 */
static velo_ast_visit_t
node_has_sockets_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->rtype != NULL && ctype_of(node) == CT_SOCKET) {
        return VELO_AST_VISIT_STOP;
    }
    if (socket_call_named(node, "listen", 6) ||
        socket_call_named(node, "listen_shared", 13) ||
        socket_call_named(node, "subprocess_socket", 17) ||
        socket_call_named(node, "connect", 7) || node_is_socket_park(node) ||
        socket_call_named(node, "sock_port", 9) ||
        socket_call_named(node, "sock_peer", 9) ||
        socket_call_named(node, "sock_shutdown_write", 19)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_sockets(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_sockets_visit, NULL);
}

/* True if @p node's subtree uses a channel — a Chan()/send/recv call, or a
 * value of type CT_CHAN. */
static velo_ast_visit_t
node_has_channels_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->rtype != NULL &&
        (ctype_of(node) == CT_CHAN || ctype_of(node) == CT_SHARED ||
         ctype_of(node) == CT_SERVED)) {
        return VELO_AST_VISIT_STOP; /* a shared handle's pool is velo__chans */
    }
    if (chan_call_named(node, "Chan", 4) || chan_call_named(node, "send", 4) ||
        node_is_chan_close(node) || node_is_chan_recv(node)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_channels(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_channels_visit, NULL);
}

/* A recv, `for v in c` or select recv arm whose element arrives in an
 * envelope -- including a by-value optional record, which keeps no region (so
 * node_recvs_byref_chan does not see it) but still reads the envelope. */
static velo_ast_visit_t
node_recvs_envelope_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    const struct velo_lang_type *fe = chan_for_elem_type(node);
    if ((node_is_chan_recv(node) &&
         chan_payload_rides_envelope(recv_payload_ctype(node))) ||
        (fe != NULL && chan_payload_rides_envelope(ctype_of_type(fe))) ||
        (node->kind == VELO_AST_RECV_ARM &&
         chan_payload_rides_envelope(
             ctype_of_type(select_case_bound_type(node))))) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* decl_has_byref_chan's combined single-node predicate: true if
 * @p node itself sends or receives an envelope channel element. */
static bool
node_has_byref_chan_use(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_recvs_envelope_visit, NULL) ||
           node_has_byref_chan_send(node);
}

/* True if any task sends or receives a BY-REFERENCE channel element — the
 * region + envelope form. Widens the region.h / region_pool.h include gate
 * (such a program uses regions with no future in sight) and pulls in the
 * envelope runtime, cgchan.h.
 *
 * AUDITED for a decl-level default (a body-only scan would miss it) and found
 * NOT reproducible, unlike decl_has_channels: a send or a
 * recv is an OPERATION on an already-live channel, not a construction --
 * `chan.send(x)` / `chan.recv()` need a bound `chan`, and a default cannot
 * reference another parameter (checker rule) or any other live binding a
 * caller might supply. The one self-contained shape that would sidestep
 * that -- construct-then-immediately-recv in one expression,
 * `Chan().recv()` -- is independently rejected: `Chan()` alone resolves to
 * `Chan[any]` (no element-type inference from the chained `.recv()`), so
 * "method call requires a struct, enum or protocol, got Chan[any]" refuses
 * it before this latch is ever reached.
 *
 * Routed through decl_has_feature (the ONE walker) anyway, despite there
 * being nothing reachable to widen it FOR today — the params scan is a proven
 * no-op by the same reasoning above, but a "nothing to widen it for"
 * argument is not trusted case-by-case (see decl_has_feature_ctx's own
 * doc). */
static bool
decl_has_byref_chan(const velo_ast_node_t *d)
{
    return decl_has_feature(d, node_has_byref_chan_use);
}

bool
program_has_byref_chan(const cg_t *cg)
{
    /* Through program_any_fn so a struct METHOD's body is scanned exactly like
     * a task's — a method may take a Chan[T] parameter and send on it, and a
     * task-only scan left the region/envelope runtime out of a program that
     * emits calls into it. */
    return program_any_fn(cg, decl_has_byref_chan);
}

/* True if @p node's subtree constructs a channel (a `Chan()` call). */
/* THE ONE WALKER true if @p pred holds
 * over any of the decl-level sites a body-only scan misses. Two shapes:
 *
 * - @p d a TASK_DECL (or a struct/enum METHOD, also a TASK_DECL): @p pred is
 *   asked of @p d's own BODY (@p d->b) and of each of its PARAMETERS' own
 *   DEFAULT value expressions. A missed default is a real hazard and
 *   is why decl_has_channels scans it: a
 *   defaulted PARAMETER's own expression (`c: Chan[int] = Chan()`) is
 *   invisible to a scan of `d->b` alone -- the default lives in the decl's
 *   param list, not its body. A method's parameter defaults are scanned
 *   like a task's.
 *
 * - @p d a STRUCT_DECL or ENUM_DECL: @p pred is asked of each of @p d's own
 *   FIELDS' own DEFAULT value expressions (@p d->items, VELO_AST_FIELD,
 *   b=default -- the field's exact twin of a parameter's default slot; a
 *   no-op for an ENUM_DECL, whose `items` are bare member IDENTs with no `b`
 *   at all, so the `f->kind == VELO_AST_FIELD` filter mirrors
 *   program_any_fn's own enum arm without needing to special-case it away),
 *   and the walker recurses into every METHOD in @p d's own methods
 *   container (@p d->b), so no caller hand-derives a fields-loop +
 *   method-loop pair of its own.
 *
 * Every per-decl scan is on this SAME walker (decl_has_byref_chan,
 * decl_has_bounded_domain, program_has_sockets, program_has_futures's
 * node_has_futures half, program_has_chan_of_container_of_struct,
 * program_calls_runtime_extern_kind, program_needs_proto_copy's
 * node_sends_cgproto_chan scan, program_uses_struct_set_of / _dict_of) rather
 * than leaving each a documented-safe-today exception: several were provably
 * unreachable via a default given TODAY's checker (a fallible construction
 * needing `!`, a statement-shaped construct that cannot be an expression, ...),
 * but a documented exception is a claim that can go stale the moment the
 * checker rule it leans on moves (see program_calls_runtime_extern_kind) --
 * routing through the walker regardless means the NEXT checker change need not
 * re-audit every latch by hand.
 *
 * Deliberately NOT extended to a decl's RETURN-TYPE annotation, a
 * parameter's own TYPE, or a field's own TYPE: those describe storage shape,
 * not a materialized value, and (like decl_has_channels's own original
 * comment already argued for Chan[T]) a value of that type reaching the
 * program through some OTHER construction is caught wherever that
 * construction's own expression is scanned -- widening to types would only
 * invite false positives from an unconstructed, never-touched
 * parameter/field. */
bool
decl_has_feature_ctx(const velo_ast_node_t *d, decl_node_pred_ctx_t pred,
                     const void *ctx)
{
    if (d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_ENUM_DECL) {
        for (size_t i = 0; i < d->items.count; i++) {
            const velo_ast_node_t *f = d->items.items[i];
            if (f->kind == VELO_AST_FIELD && f->b != NULL && pred(f->b, ctx)) {
                return true;
            }
        }
        if (d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                if (decl_has_feature_ctx(d->b->items.items[m], pred, ctx)) {
                    return true;
                }
            }
        }
        return false;
    }
    if (pred(d->b, ctx)) {
        return true;
    }
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *p = d->items.items[i];
        if (p->kind == VELO_AST_PARAM && p->b != NULL && pred(p->b, ctx)) {
            return true;
        }
    }
    return false;
}

/* decl_has_feature_ctx's trampoline for a caller whose predicate takes no
 * context beyond the node -- every existing single-arg `node_has_*`
 * detector qualifies (node_has_channels, node_has_byref_chan_send, ...). @p
 * ctx is the ADDRESS of the caller's own plain-predicate variable (see
 * decl_has_feature), read back through an explicit cast rather than an
 * implicit `const void *` -> function-pointer-pointer conversion. */
static bool
decl_feature_trampoline(const velo_ast_node_t *node, const void *ctx)
{
    bool (*pred)(const velo_ast_node_t *) =
        *(bool (*const *)(const velo_ast_node_t *))ctx;
    return pred(node);
}

/* Plain-predicate convenience wrapper over decl_has_feature_ctx, for a
 * caller with nothing extra to pass -- still the ONE walker underneath.
 * Exported (codegen_feature_internal.h): codegen_struct_proto.c's
 * program_needs_proto_copy reaches it for its own plain single-node predicate,
 * node_sends_cgproto_chan. */
bool
decl_has_feature(const velo_ast_node_t *d,
                 bool (*pred)(const velo_ast_node_t *))
{
    return decl_has_feature_ctx(d, decl_feature_trampoline,
                                (const void *)&pred);
}

static bool
decl_has_channels(const velo_ast_node_t *d)
{
    return decl_has_feature(d, node_has_channels);
}

/* True if @p node's subtree opens a BOUNDED `with Domain(<deadline>)` — a WITH
 * carrying a duration expression rather than a bare scope. */
static velo_ast_visit_t
node_has_bounded_domain_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_WITH && velo_ast_with_deadline(node) != NULL) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_bounded_domain(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_bounded_domain_visit, NULL);
}

/* routed through the ONE walker like decl_has_channels beside
 * it, though a `with Domain(...)` is a STATEMENT and so can never occupy a
 * parameter's own DEFAULT expression (a bare expression slot) -- the added
 * params scan is therefore a proven no-op, same reasoning as
 * task_has_async_call_any's LET/ASSIGN shape (codegen_classify_await.c).
 *
 * Reached only through program_any_fn below, which already flattens a
 * struct/enum's fields and methods itself before calling this predicate on
 * each bare FIELD node / method TASK_DECL individually — never on a whole
 * STRUCT_DECL/ENUM_DECL — so decl_has_feature_ctx's own STRUCT/ENUM branch
 * is never exercised via this caller (a FIELD node falls through to the
 * walker's generic branch instead, where `pred(d->b)` is the field's own
 * default and the params loop is a harmless no-op — a FIELD has no
 * VELO_AST_PARAM items). Noted so a future reader does not assume this
 * caller exercises both of the walker's branches the way the STRUCT/ENUM-
 * decl-direct callers (program_uses_struct_set_of and siblings) do. */
static bool
decl_has_bounded_domain(const velo_ast_node_t *d)
{
    return decl_has_feature(d, node_has_bounded_domain);
}

/* True if any native function opens a SCOPE-DEADLINED Domain, so the
 * emitted task struct needs the per-scope deadline array and every wait on a
 * child needs its bounded form.
 *
 * FLAG-GATED rather than emitted unconditionally, deliberately: an unbounded
 * program then emits exactly the C it did before this feature, so the deadline
 * machinery costs nothing where it is not used and the diff of this slice does
 * not touch 142 examples' output. Same shape as native_has_futures /
 * _has_channels above. */
bool
program_has_bounded_domain(const cg_t *cg)
{
    return program_any_fn(cg, decl_has_bounded_domain);
}

/* True if @p node's subtree holds a `spawn` the checker classifies
 * REMOTE-SAFE — asked of THE placement predicate
 * (velo/lang/placement.h), never re-derived from the node's markers, so
 * this include latch and the spawn emitter cannot disagree about which
 * sites name velo_cg_place(). */
static velo_ast_visit_t
node_has_placed_spawn_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (node->kind == VELO_AST_SPAWN &&
        velo_lang_spawn_placement(node, NULL) == VELO_LANG_PLACE_REMOTE_SAFE) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
node_has_placed_spawn(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, node_has_placed_spawn_visit, NULL);
}

/* Routed through the one walker like decl_has_bounded_domain above. */
static bool
decl_has_placed_spawn(const velo_ast_node_t *d)
{
    return decl_has_feature(d, node_has_placed_spawn);
}

/* True if any native function holds a placed spawn (the lang_cluster.h
 * include latch, native_has_placed_spawn). */
bool
program_has_placed_spawn(const cg_t *cg)
{
    return program_any_fn(cg, decl_has_placed_spawn);
}

/* True if any native function uses a channel (needs the channel-pool +
 * recv-park). */
bool
program_has_channels(const cg_t *cg)
{
    /* Through program_any_fn, like every other body-feature detector, and for a
     * reason beyond consistency here: this gate NESTS the by-ref envelope
     * include (cgchan.h) inside itself, and its dependent
     * native_has_byref_chan already scans method bodies. A struct method that
     * mints and sends on its own channel would otherwise set the inner flag
     * with the outer one false — chan.h and cgchan.h both left out of C that
     * calls into them. */
    return program_any_fn(cg, decl_has_channels);
}

static velo_ast_visit_t
node_has_shared_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    return node->rtype != NULL && ctype_of(node) == CT_SHARED
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static bool
decl_has_shared(const velo_ast_node_t *decl)
{
    return velo_ast_visit(decl, node_has_shared_visit, NULL);
}

/* True if any task or method holds a shared Dict / shared Set value: the
 * emitted C then includes cgshared.h. */
bool
program_has_shared(const cg_t *cg)
{
    return program_any_fn(cg, decl_has_shared);
}

static velo_ast_visit_t
node_has_served_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    return node->rtype != NULL && ctype_of(node) == CT_SERVED
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static bool
decl_has_served(const velo_ast_node_t *decl)
{
    return velo_ast_visit(decl, node_has_served_visit, NULL);
}

/* True if any task or method holds a served Dict: the emitted C then
 * includes cgserved.h. */
bool
program_has_served(const cg_t *cg)
{
    return program_any_fn(cg, decl_has_served);
}

/* Any `@extern` declaration carrying an `Emit[T]` callback slot (GI 7a)
 * — the program then boots the run's chan host and links envelopes. */
bool
program_has_emit(const cg_t *cg)
{
    /* An EMIT_FN slot of the recorded plan. */
    for (size_t i = 0; cg->extplan != NULL && i < cg->extplan->n_decls; i++) {
        const velo_lang_extern_decl_plan_t *dp = &cg->extplan->decls[i];
        for (uint8_t c = 0; c < dp->nslots; c++) {
            if (dp->slots[c].kind == VELO_EXTERN_EMIT_FN) {
                return true;
            }
        }
    }
    return false;
}

/* True if any task OR struct method uses a Socket (needs the socket-pool +
 * fd-park machinery). The method arm matters: program_builtin_eu_type finds
 * a method's connect() and emits the eu wrapper, so missing it here left
 * the pool undeclared while the wrapper called it (review find).
 *
 * routed through decl_has_feature (one call covers a TASK_DECL's own body +
 * param defaults, or a STRUCT/ENUM's own field defaults + every method's body +
 * param defaults), replacing a task arm that scanned only `d->b` beside a
 * method arm that passed the whole method node straight to node_has_sockets.
 * AUDITED for decl-level defaults and found NOT reproducible: every way to
 * construct a Socket (`connect`/ `listen`) is FALLIBLE, so reaching one needs
 * `!` or a `match` to handle the error half. `match` is a statement and cannot
 * be a default at all, and `!` inside ANY default -- independent of what it
 * propagates -- is rejected by the checker before this latch is ever reached:
 * `tc->cur_ret` is not the enclosing task's own (fallible) return type while a
 * default is being checked, so `'!' returns the error to the caller, so the
 * enclosing task must be declared fallible'` fires even when the task genuinely
 * IS declared fallible (probed with a minimal repro against an unrelated `error
 * struct`/`! E` pair -- a pre-existing checker gap, not a scan-domain one). No
 * default can hold a Socket until that gap closes, so the widened scan is a
 * proven no-op today -- routed through the walker anyway
 * (decl_has_feature_ctx's doc). */
bool
program_has_sockets(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if ((d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            decl_has_feature(d, node_has_sockets)) {
            return true;
        }
    }
    return false;
}

/* True if any task binds/awaits a future (needs the future-pool machinery) —
 * including the sync-call-to-async shape, whose synthetic future is invisible
 * to the pure node_has_futures walk.
 *
 * node_has_futures's own half is routed through
 * decl_has_feature (so a task's own parameter defaults are scanned too, not
 * only its body) -- AUDITED for decl-level defaults and found NOT
 * reproducible for either half: `node_has_futures` matches only an `await`
 * EXPRESSION or a `spawn` bound via LET/ASSIGN, and `task_has_async_call_any`
 * matches only a LET/ASSIGN whose rhs is an admitted sync-call-to-async.
 * `await`/`spawn` bound via LET/ASSIGN is STATEMENT-shaped -- a parameter
 * default is a bare expression, and there is no default spelling that is
 * itself a LET/ASSIGN statement. A default that merely CALLS an async task
 * (`x: int = helper()`, `helper` containing a `sleep`) does reach the
 * emitter, but as an ordinary expression it fails a DIFFERENT, earlier gate
 * first (probed: `decline: ...: param type not native (or a non-native
 * default...)`, codegen.c's own param-defaults-must-lower-natively check) --
 * a safe DECLINE (exit 3), never the uncompilable-C class this audit is
 * hunting for.
 *
 * `task_has_async_call_any` itself is left OUTSIDE decl_has_feature (unlike
 * its node_has_futures sibling on the same line): it needs the whole @p d
 * (task_has_domain(task) reads the decl, not an expression subtree) and a
 * per-decl @p mod, neither of which fits decl_has_feature_ctx's node+ctx
 * shape without losing the "whole decl" access its own logic depends on --
 * and its LET/ASSIGN-statement shape makes it exactly as unreachable via a
 * default as node_has_futures's own LET/ASSIGN arm, by the same grammar
 * argument above, so there is nothing to widen it FOR either.
 *
 * The scan covers struct/enum methods too, like every sibling in this
 * cluster (program_has_sockets, program_has_chan_of_container_of_struct,
 * program_calls_runtime_extern_kind, program_uses_struct_set_of/_dict_of) and
 * program_has_async (one screen up), for the identical suspending-construct
 * concern: "an async METHOD emits velo_task_sleep_ms
 * and friends exactly as a task does, and a walk that saw only TASK_DECLs
 * left velo/timer.h out of the includes while a method body called into it
 * -- uncompilable C". The same risk applies
 * here to the future-pool machinery: a struct/enum method that awaits or
 * binds a sync-call-to-async future must be visible to this scan. */
bool
program_has_futures(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL &&
            (decl_has_feature(d, node_has_futures) ||
             task_has_async_call_any(cg, d->mod_id, d))) {
            return true;
        }
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL) {
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (decl_has_feature(md, node_has_futures) ||
                    task_has_async_call_any(cg, md->mod_id, md)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* Is @p d an `@extern` declaration (an opaque handle struct, or a body-less
 * foreign function)? Such a decl emits NO C of its own — the `#include` its
 * `@extern[header=...]` names provides the type / prototype — so it is SKIPPED
 * in every emission loop; its `name=` is used verbatim as the C type / symbol.
 */
bool
decl_is_extern(const velo_ast_node_t *d)
{
    return (d->kind == VELO_AST_STRUCT_DECL && d->flag) ||
           (d->kind == VELO_AST_TASK_DECL && d->b == NULL);
}
