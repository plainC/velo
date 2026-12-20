/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_eq_nest.c
 * @brief C backend: the minted recursive `_eq` of a nested container.
 *
 * A List/Dict whose element is itself a List/Dict, held in a struct or tuple
 * field, compares through a per-shape velo_cgnest_* `_eq` helper: which shapes
 * need one (nest_eq_needed), its token and C name, the element comparison it
 * emits, and the program-wide collection and emission
 * (emit_native_nested_container_eq). The seam is codegen_types_internal.h.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* the joint every minted _eu/_tup/_nest name is built on */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* is @p t a List/Dict shape whose OWN element is ITSELF a
 * List/Dict — the only shapes that need a MINTED recursive `_eq` helper
 * (emit_nest_container_eq). A List[X]/Dict[K,X] whose element X is a
 * scalar/str/float already has a fixed GLOBAL comparator in cgobj.h
 * (velo_cglist_i64_eq and its str/f64 siblings); one whose element is a
 * TUPLE already has its per-shape `_list_eq`/`_dict_eq`/`_dict_ii_eq`
 * (keyed by the TUPLE's own shape, not this type) — neither
 * needs a NEW name. Only "one more level of List/Dict" is genuinely new
 * ground, and it recurses: a 3-deep List[List[List[int]]] needs a mint at
 * EVERY level, which is why the collector below re-applies this same
 * predicate to @p t's own element. */
bool
nest_eq_needed(const struct velo_lang_type *t)
{
    /* Resolved defensively, matching every sibling predicate this feature
     * added (container_value_eq_ok, nest_eq_token, nest_eq_token_buf,
     * emit_elem_eq_expr) — every current call site already pre-resolves
     * its argument, so this is not a live bug, just keeping the pattern
     * uniform (velo-reviewer nit, 2026-09-26). */
    t = tsubst_resolve(t);
    cg_ctype_t ct = ctype_of_type(t);
    if (ct != CT_LIST_I64 && ct != CT_DICT_SI && ct != CT_DICT_II) {
        return false;
    }
    cg_ctype_t ect = ctype_of_type(tsubst_resolve(t->elem));
    return ect == CT_LIST_I64 || ect == CT_DICT_SI || ect == CT_DICT_II;
}

/* ONE recursive TOKEN per nesting level, the nested-container
 * analogue of ct_token_buf's CT_LIST_I64 arm — except THAT table collapses
 * every List onto one "list" token on purpose (a List's C representation
 * never varies by element, cgobj.h's own dispatch table doc explains why),
 * which is exactly wrong here: two shapes with different bottom leaves need
 * DIFFERENT bodies and therefore different names. So this walks the WHOLE
 * type structurally instead of stopping at the outer kind. An int/bool/enum
 * leaf shares ONE token ("i64") deliberately, not lossily — all three
 * compare via the identical raw-slot `==` inside emit_elem_eq_expr, so
 * naming them alike names two identical C bodies with one name, the same
 * non-lossy collapse ct_token_buf's own CT_LIST_I64 comment argues for. A
 * tuple leaf reuses emit_tup_cname wholesale (already injective per shape)
 * rather than re-deriving a second naming scheme for the same type. */
static void
nest_eq_token(cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    switch (ctype_of_type(t)) {
    case CT_INT:
    case CT_BOOL:
    case CT_ENUM:
        fputs("i64", cg->out);
        return;
    case CT_FLOAT:
        fputs("f64", cg->out);
        return;
    case CT_STRING:
        fputs("str", cg->out);
        return;
    case CT_TUPLE:
        emit_tup_cname(cg, t);
        return;
    case CT_OPTIONAL:
        emit_opt_cname(cg, t);
        return;
    case CT_LIST_I64:
        fputs("list_", cg->out);
        nest_eq_token(cg, tsubst_resolve(t->elem));
        return;
    case CT_DICT_SI:
        fputs("dict_", cg->out);
        nest_eq_token(cg, tsubst_resolve(t->elem));
        return;
    case CT_DICT_II:
        fputs("dictii_", cg->out);
        nest_eq_token(cg, tsubst_resolve(t->elem));
        return;
    default:
        /* Unreachable: every caller reaches this only under
         * container_value_eq_ok's own switch, which already refused
         * anything else — streamed rather than cg_fail'd, the same posture
         * ct_token_buf's own unreachable arms take, since this namer is
         * never the FIRST place such a type would be caught. */
        fputs("bad", cg->out);
        return;
    }
}

/* the canonical C name for shape @p t's own recursive equality
 * helper (nest_eq_needed(t) must hold at every call site) — the nested-
 * container analogue of emit_tup_cname. A List/Dict has no per-shape STRUCT
 * TYPE to key a typedef off (every List is `velo_list_i64`, every str-keyed
 * Dict `velo_cgdict`, ... regardless of element), so the name is built
 * structurally from the WHOLE type instead via nest_eq_token. Two
 * structurally equal types (velo_lang_type_eq) produce the same name, which
 * is what lets the per-program dedup (emit_native_nested_container_eq) and
 * every call site (the top-level `==` dispatch, and an outer shape's own
 * mint body) agree — the same contract emit_tup_cname keeps for tuples. */
static void
emit_nest_cname(cg_t *cg, const struct velo_lang_type *t)
{
    fputs("velo_cgnest_", cg->out);
    nest_eq_token(cg, t);
}

/* CX_DELEGATE trampoline for emit_nest_cname — the type payload IS the
 * shape (see cx_emit_tup_cname's identical shape). */
void
cx_emit_nest_cname(cg_t *cg, const cx_node_t *self)
{
    emit_nest_cname(cg, self->type);
}

/* emit a boolean C EXPRESSION comparing two container-SLOT
 * values (@p a_expr / @p b_expr, each an already-spelled-out int64_t slot
 * read) whose VALUE type is @p elem — the per-element dispatch every minted
 * nested-container `_eq` body (emit_nest_container_eq) shares, so a leaf and
 * a further-nested element are told apart in exactly ONE place: a raw int64
 * `==` for int/bool/enum, velo_cgslot_f64_eq for a float (IEEE, matching the
 * VM: [nan] != [nan], [-0.0] == [0.0]), velo_cgstr_eq by content for a str,
 * the tuple shape's own by-value `_eq` for a tuple, that SAME
 * shape's `_list_eq`/`_dict_eq`/`_dict_ii_eq` when the slot
 * holds a List/Dict OF tuples, the matching GLOBAL scalar/str/float
 * container helper (cgobj.h) when the slot holds a List/Dict whose OWN
 * element is a scalar/str/float, and this same mint family's own name
 * (emit_nest_cname) when it goes deeper still — which is what lets a
 * 3+-level nesting compose without inlining a per-depth copy of this
 * switch. */
void
emit_elem_eq_expr(cg_t *cg, const struct velo_lang_type *elem,
                  const char *a_expr, const char *b_expr)
{
    elem = tsubst_resolve(elem);
    switch (ctype_of_type(elem)) {
    case CT_INT:
    case CT_BOOL:
    case CT_ENUM:
        fprintf(cg->out, "(%s) == (%s)", a_expr, b_expr);
        return;
    case CT_FLOAT:
        fprintf(cg->out, "velo_cgslot_f64_eq(%s, %s)", a_expr, b_expr);
        return;
    case CT_STRING:
        /* NULL-safe: a `str | None` element's None is the NULL string */
        fprintf(cg->out,
                "velo_cgstr_opt_eq((velo_cgstr *)%s, (velo_cgstr *)%s)", a_expr,
                b_expr);
        return;
    case CT_OPTIONAL:
        /* a by-value `T | None` slot: its family's cell, 0 = None */
        emit_opt_cname(cg, elem);
        fputs(VELO_MANGLE_JOINT_INTERNAL "eq(", cg->out);
        emit_opt_cname(cg, elem);
        fprintf(cg->out, VELO_MANGLE_JOINT_INTERNAL "slot_get(%s), ", a_expr);
        emit_opt_cname(cg, elem);
        fprintf(cg->out, VELO_MANGLE_JOINT_INTERNAL "slot_get(%s))", b_expr);
        return;
    case CT_TUPLE:
        emit_tup_cname(cg, elem);
        fputs(VELO_MANGLE_JOINT_INTERNAL "eq(*(", cg->out);
        emit_tup_cname(cg, elem);
        fprintf(cg->out, " *)%s, *(", a_expr);
        emit_tup_cname(cg, elem);
        fprintf(cg->out, " *)%s)", b_expr);
        return;
    case CT_LIST_I64:
    case CT_DICT_SI:
    case CT_DICT_II: {
        const struct velo_lang_type *inner = tsubst_resolve(elem->elem);
        cg_ctype_t ect = ctype_of_type(elem);
        cg_ctype_t ict = ctype_of_type(inner);
        const char *ptrty = ect == CT_LIST_I64  ? "velo_list_i64"
                            : ect == CT_DICT_SI ? "velo_cgdict"
                                                : "velo_cgdict_ii";
        if (ict == CT_TUPLE || ict == CT_OPTIONAL) {
            if (ict == CT_TUPLE) {
                emit_tup_cname(cg, inner);
            } else {
                emit_opt_cname(cg, inner);
            }
            fputs(ect == CT_LIST_I64  ? VELO_MANGLE_JOINT_INTERNAL "list_eq"
                  : ect == CT_DICT_SI ? VELO_MANGLE_JOINT_INTERNAL "dict_eq"
                                      : VELO_MANGLE_JOINT_INTERNAL "dict_ii_eq",
                  cg->out);
        } else if (ict == CT_LIST_I64 || ict == CT_DICT_SI ||
                   ict == CT_DICT_II) {
            emit_nest_cname(cg, elem);
        } else {
            /* scalar/str/float element -> the matching GLOBAL helper, the
             * same str_val/f64_val selection the top-level `==` dispatch
             * makes (lower_native_expr), just spelled here for a NESTED
             * value instead of the outer operand. */
            bool str_val = ict == CT_STRING;
            bool f64_val = ict == CT_FLOAT;
            const char *gfn;
            if (ect == CT_LIST_I64) {
                gfn = str_val   ? "velo_cglist_str_eq"
                      : f64_val ? "velo_cglist_f64_eq"
                                : "velo_cglist_i64_eq";
            } else if (ect == CT_DICT_SI) {
                gfn = str_val   ? "velo_cgdict_str_eq"
                      : f64_val ? "velo_cgdict_f64_eq"
                                : "velo_cgdict_eq";
            } else {
                gfn = str_val   ? "velo_cgdict_ii_str_eq"
                      : f64_val ? "velo_cgdict_ii_f64_eq"
                                : "velo_cgdict_ii_eq";
            }
            fputs(gfn, cg->out);
        }
        fprintf(cg->out, "((%s *)%s, (%s *)%s)", ptrty, a_expr, ptrty, b_expr);
        return;
    }
    default:
        /* Unreachable under container_value_eq_ok's own gate. */
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a nested container element does not lower natively for '=='");
        return;
    }
}

/* emit shape @p t's own recursive equality helper (nest_eq_needed
 * must hold), named by emit_nest_cname — dispatched to from the top-level
 * `==` on two values of exactly this shape (lower_native_expr), an OUTER
 * container's own mint when its element is this shape
 * (emit_elem_eq_expr's CT_LIST_I64/CT_DICT_SI/CT_DICT_II arm), and
 * (recursively) this very function when @p t goes another level deeper
 * still. Each is a plain length/key-driven walk, matching
 * emit_tuple_container_eq's own three-per-kind shape rather than
 * parameterising it — the same posture cgobj.h's hand-written family takes
 * for boilerplate this size. */
static void
emit_nest_container_eq(cg_t *cg, const struct velo_lang_type *t)
{
    cg_ctype_t ct = ctype_of_type(t);
    const struct velo_lang_type *elem = tsubst_resolve(t->elem);
    fputs("static inline bool\n", cg->out);
    emit_nest_cname(cg, t);
    if (ct == CT_LIST_I64) {
        fputs("(velo_list_i64 *velo__a, velo_list_i64 *velo__b)\n{\n"
              "    if (velo__a->velo__len != velo__b->velo__len) {\n"
              "        return false;\n"
              "    }\n"
              "    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; "
              "velo__k++) {\n"
              "        if (!(",
              cg->out);
        emit_elem_eq_expr(cg, elem, "velo__a->velo__items[velo__k]",
                          "velo__b->velo__items[velo__k]");
        fputs(")) {\n"
              "            return false;\n"
              "        }\n"
              "    }\n"
              "    return true;\n"
              "}\n\n",
              cg->out);
        return;
    }
    if (ct == CT_DICT_SI) {
        fputs("(velo_cgdict *velo__a, velo_cgdict *velo__b)\n{\n"
              "    if (velo__a->velo__len != velo__b->velo__len) {\n"
              "        return false;\n"
              "    }\n"
              "    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; "
              "velo__k++) {\n"
              "        int64_t velo__at = velo_cgdict_find(velo__b, "
              "(velo_cgstr *)velo__a->velo__keys[velo__k]);\n"
              "        if (velo__at < 0 || !(",
              cg->out);
        emit_elem_eq_expr(cg, elem, "velo__a->velo__values[velo__k]",
                          "velo__b->velo__values[velo__at]");
        fputs(")) {\n"
              "            return false;\n"
              "        }\n"
              "    }\n"
              "    return true;\n"
              "}\n\n",
              cg->out);
        return;
    }
    /* CT_DICT_II */
    fputs("(velo_cgdict_ii *velo__a, velo_cgdict_ii *velo__b)\n{\n"
          "    if (velo__a->velo__len != velo__b->velo__len) {\n"
          "        return false;\n"
          "    }\n"
          "    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; "
          "velo__k++) {\n"
          "        int64_t velo__at = velo_cgdict_ii_find(velo__b, "
          "velo__a->velo__keys[velo__k]);\n"
          "        if (velo__at < 0 || !(",
          cg->out);
    emit_elem_eq_expr(cg, elem, "velo__a->velo__values[velo__k]",
                      "velo__b->velo__values[velo__at]");
    fputs(")) {\n"
          "            return false;\n"
          "        }\n"
          "    }\n"
          "    return true;\n"
          "}\n\n",
          cg->out);
}

/* The most distinct nested-container equality shapes one program may lower —
 * sized like the tuple-shape table's 16 (VELO_CG_MAX_TUPLE_SHAPES); past it
 * the program declines. */
#define VELO_CG_MAX_NEST_EQ_SHAPES 16
/* emit nested-container equality shape @p t's helper (and, first,
 * its own element's when that needs one too) at most ONCE per translation
 * unit: wrapped in `#ifndef <name>__once`, so the tuple typedef phase (a
 * tuple shape's `_eq` mints the helpers its nested container positions call,
 * before the program-wide nested-container collector has run) and the
 * collector (emit_native_nested_container_eq) can both reach one shape
 * without a redefinition. The collector's forward declarations stay
 * unguarded (a redeclaration is legal C). */
void
emit_nest_eq_once(cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    const struct velo_lang_type *inner = tsubst_resolve(t->elem);
    if (nest_eq_needed(inner)) {
        emit_nest_eq_once(cg, inner);
    }
    fputs("#ifndef ", cg->out);
    emit_nest_cname(cg, t);
    fputs("__once\n#define ", cg->out);
    emit_nest_cname(cg, t);
    fputs("__once 1\n", cg->out);
    emit_nest_container_eq(cg, t);
    fputs("#endif\n", cg->out);
}

/* The dedup KEY buffer size — see nest_eq_cname_buf's own doc for why the
 * key is a rendered NAME rather than a velo_lang_type_eq comparison. Sized
 * generously over CG_CNAME_BUF_MAX (one tuple POSITION's token): a
 * nest-eq name embeds a whole per-shape tuple NAME (emit_tup_cname's own
 * output, not just one position) at its leaf, plus one "list_"/"dict_"/
 * "dictii_" segment per nesting level. */
#define VELO_CG_NEST_NAME_BUF 256

/* buffered TOKEN builder for nest_eq_cname_buf's dedup key — the
 * buffered twin of nest_eq_token, on the identical recursion, so the two can
 * never name a shape differently. False on a name past the buffer
 * (defensive; the emitted, unbuffered form stays unbounded, the same
 * buffered/streamed posture ct_token_buf/emit_ct_token already take). */
static bool
nest_eq_token_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
                  size_t cap)
{
    t = tsubst_resolve(t);
    int n;
    switch (ctype_of_type(t)) {
    case CT_INT:
    case CT_BOOL:
    case CT_ENUM:
        n = snprintf(buf, cap, "i64");
        return n > 0 && (size_t)n < cap;
    case CT_FLOAT:
        n = snprintf(buf, cap, "f64");
        return n > 0 && (size_t)n < cap;
    case CT_STRING:
        n = snprintf(buf, cap, "str");
        return n > 0 && (size_t)n < cap;
    case CT_TUPLE:
        return tup_cname_buf(cg, t, buf, cap); /* cg names an enum position */
    case CT_OPTIONAL:
        return opt_cname_buf(cg, t, buf, cap); /* cg names an enum payload */
    case CT_LIST_I64:
    case CT_DICT_SI:
    case CT_DICT_II: {
        const char *pfx = ctype_of_type(t) == CT_LIST_I64  ? "list_"
                          : ctype_of_type(t) == CT_DICT_SI ? "dict_"
                                                           : "dictii_";
        int w = snprintf(buf, cap, "%s", pfx);
        if (w <= 0 || (size_t)w >= cap) {
            return false;
        }
        return nest_eq_token_buf(cg, tsubst_resolve(t->elem), buf + w,
                                 cap - (size_t)w);
    }
    default:
        return false;
    }
}

/* render shape @p t's canonical nest-eq NAME into @p buf — the
 * DEDUP KEY collect_nest_eq_shape compares candidates by, in place of
 * velo_lang_type_eq. It must be a RENDERED NAME rather than the front-end
 * type-identity check emit_native_tuple_typedefs' own dedup uses for
 * tuples, because two DIFFERENT front-end types can share ONE nested-
 * container C representation: a UNIFORM tuple (`List[Tuple[int, int]]`,
 * whose checker-collapsed element the AST still tags VELO_LT_TUPLE) and a
 * genuine `List[List[int]]` both carry ctype CT_LIST_I64 all the way down
 * and so must mint exactly ONE function between them — but
 * velo_lang_type_eq's kind check (VELO_LT_TUPLE != VELO_LT_LIST) tells them
 * apart, which would silently mint TWO functions under the SAME rendered
 * name (nest_eq_token already collapses a uniform tuple onto the plain-list
 * spelling, same as ctype_of_type does for comparison purposes) — a C
 * "redefinition" error, caught by a repro exercising both shapes together
 * (2026-09-26 review). Keying dedup on the name this function renders is
 * what makes the array's identity test agree with what emit_nest_cname
 * will actually WRITE. */
static bool
nest_eq_cname_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
                  size_t cap)
{
    int n = snprintf(buf, cap, "velo_cgnest_");
    if (n <= 0 || (size_t)n >= cap) {
        return false;
    }
    return nest_eq_token_buf(cg, t, buf + n, cap - (size_t)n);
}

/* Dedup-add nested-container shape @p t into @p seen/@p seen_names (identity
 * = the RENDERED NAME, nest_eq_cname_buf — see its own doc for why NOT
 * velo_lang_type_eq). Also collects @p t's own element when THAT needs a
 * mint too (nest_eq_needed) — a 3+-deep nesting's outer shape calls the
 * inner one, so both must be minted, and a caller may only ever have found
 * the outer one via an AST `==` node. */
static bool
collect_nest_eq_shape(cg_t *cg, const struct velo_lang_type *t,
                      const struct velo_lang_type **seen,
                      char seen_names[][VELO_CG_NEST_NAME_BUF], int *nseen,
                      const velo_ast_node_t *at)
{
    char name[VELO_CG_NEST_NAME_BUF];
    if (!nest_eq_cname_buf(cg, t, name, sizeof name)) {
        cg_fail(cg, at, VELO_CG_UNSUPPORTED,
                "a nested-container equality shape's name is too long");
        return false;
    }
    for (int k = 0; k < *nseen; k++) {
        if (strcmp(seen_names[k], name) == 0) {
            return true;
        }
    }
    if (*nseen == VELO_CG_MAX_NEST_EQ_SHAPES) {
        cg_fail(cg, at, VELO_CG_UNSUPPORTED,
                "too many distinct nested-container equality shapes");
        return false;
    }
    seen[*nseen] = t;
    memcpy(seen_names[*nseen], name, sizeof name);
    (*nseen)++;
    const struct velo_lang_type *inner = tsubst_resolve(t->elem);
    if (nest_eq_needed(inner)) {
        return collect_nest_eq_shape(cg, inner, seen, seen_names, nseen, at);
    }
    return true;
}

/* Walk @p n's subtree collecting every `==`/`!=` operand's TYPE that needs a
 * nested-container mint (nest_eq_needed) — the emission-side twin of the
 * gate arm that admits it (codegen_gate.c). Unlike collect_tuple_shapes_node
 * (which collects a tuple shape from ANY expression's rtype, since a bare
 * tuple value needs its typedef+copy-fn regardless of whether `==` ever
 * touches it), a List/Dict needs nothing minted UNLESS `==`/`!=` actually
 * compares it — every other use of the type rides the ordinary generic
 * velo_list_i64/velo_cgdict[_ii] machinery unchanged — so this walker keys
 * specifically on the BINARY node, not on every node's rtype. */
struct nest_eq_walk {
    cg_t *cg;
    const struct velo_lang_type **seen;
    char (*seen_names)[VELO_CG_NEST_NAME_BUF];
    int *nseen;
};

static velo_ast_visit_t
collect_nest_eq_shapes_visit(const velo_ast_node_t *n, void *ctx)
{
    const struct nest_eq_walk *w = ctx;
    if (w->cg->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_BINARY &&
        (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) && n->a != NULL) {
        const struct velo_lang_type *at = tsubst_resolve(n->a->rtype);
        if (nest_eq_needed(at) &&
            !collect_nest_eq_shape(w->cg, at, w->seen, w->seen_names, w->nseen,
                                   n)) {
            return VELO_AST_VISIT_SKIP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
collect_nest_eq_shapes_node(cg_t *cg, const velo_ast_node_t *n,
                            const struct velo_lang_type **seen,
                            char seen_names[][VELO_CG_NEST_NAME_BUF],
                            int *nseen)
{
    struct nest_eq_walk w = {cg, seen, seen_names, nseen};
    (void)velo_ast_visit(n, collect_nest_eq_shapes_visit, &w);
}

/* emit every distinct nested-container equality shape the
 * program's `==`/`!=` operators reach (List[List[T]], Dict[K,List[T]],
 * List[Dict[..]], ... to any depth), deduped by RENDERED NAME
 * (nest_eq_cname_buf — see collect_nest_eq_shape's own doc for why not
 * velo_lang_type_eq) — the nested-container analogue of the per-program
 * dedup discipline emit_native_tuple_typedefs uses for tuple shapes. Unlike
 * a tuple, a List/Dict has no per-shape STRUCT TYPE to typedef first (every
 * List is `velo_list_i64` regardless of element), so there is nothing to
 * emit here but the `_eq` FUNCTION itself. The traversal scope (struct
 * methods, enum methods, task bodies) mirrors emit_native_tuple_typedefs'
 * own driver loop, minus that function's struct-field and extern-return-
 * type steps: neither applies here, since the only thing this collects is
 * an ACTUAL `==`/`!=` node, and a type annotation or an extern signature is
 * never one. Every shape is FORWARD-DECLARED before any body is emitted,
 * because a 3+-level nesting's outer shape calls its inner one, and
 * collection order does not by itself guarantee the inner shape was seen
 * (and thus declared) first. Called AFTER emit_native_tuple_typedefs (its
 * caller) so a nested shape whose leaf is a tuple can call that tuple's
 * already-DEFINED `_eq`/`_list_eq`/`_dict_eq`/`_dict_ii_eq` without a
 * forward declaration of its own. */
void
emit_native_nested_container_eq(cg_t *cg)
{
    const struct velo_lang_type *seen[VELO_CG_MAX_NEST_EQ_SHAPES];
    char seen_names[VELO_CG_MAX_NEST_EQ_SHAPES][VELO_CG_NEST_NAME_BUF];
    int nseen = 0;
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const velo_ast_node_t *fns1[1] = {d};
        const velo_ast_node_t *const *fns = fns1;
        size_t nfns = 1;
        /* A struct's and an enum's METHODS live in the same shape
         * (`d->b->items`),
         * unlike emit_native_tuple_typedefs' own driver, which walks a
         * STRUCT's field annotations FIRST (a shape can be held BY VALUE in
         * a field) before falling into this identical methods step — a
         * step this walker has no equivalent of, since a `==`/`!=` node
         * can never be a field annotation. Merged into one arm (rather than
         * two branches with one identical body) is not a style
         * preference: clang-tidy's bugprone-branch-clone flagged the
         * split as a real duplicate when this was written as two `if`s. */
        if (d->kind == VELO_AST_STRUCT_DECL || d->kind == VELO_AST_ENUM_DECL) {
            if (d->b == NULL) {
                continue;
            }
            fns = (const velo_ast_node_t *const *)d->b->items.items;
            nfns = d->b->items.count;
        } else if (d->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        for (size_t f = 0; f < nfns && !cg->failed; f++) {
            collect_nest_eq_shapes_node(cg, fns[f], seen, seen_names, &nseen);
        }
    }
    if (cg->failed || nseen == 0) {
        return;
    }
    for (int i = 0; i < nseen; i++) {
        cg_ctype_t ct = ctype_of_type(seen[i]);
        fputs("static inline bool\n", cg->out);
        emit_nest_cname(cg, seen[i]);
        if (ct == CT_LIST_I64) {
            fputs("(velo_list_i64 *, velo_list_i64 *);\n", cg->out);
        } else if (ct == CT_DICT_SI) {
            fputs("(velo_cgdict *, velo_cgdict *);\n", cg->out);
        } else {
            fputs("(velo_cgdict_ii *, velo_cgdict_ii *);\n", cg->out);
        }
    }
    fputc('\n', cg->out);
    for (int i = 0; i < nseen; i++) {
        emit_nest_eq_once(cg, seen[i]);
    }
}
