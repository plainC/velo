/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_eq_tuple.c
 * @brief C backend: the per-program tuple typedef registry and its helpers.
 *
 * The distinct tuple shapes of a program (collect_tuple_shape: dedup on the
 * rendered C name), and the velo_cgtup_* typedef each shape gets with its
 * `_eq`, `_copy` and Dict-merge `pair` helpers (emit_native_tuple_typedefs).
 * A tuple's token and name live in codegen_eq.c. The seam is
 * codegen_types_internal.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h"
#include "velo/lang/type.h"

/* The most distinct heterogeneous tuple shapes one program may lower —
 * sized like the eu typedef table's 16; past it the program declines. */
#define VELO_CG_MAX_TUPLE_SHAPES 16

/* Whether two
 * per-shape tuple types emit the SAME C name — THE identity the tuple registry
 * and the errunion registry's tuple arm dedup on. The C name is built from the
 * ctype TOKEN table, which erases everything the C representation erases:
 * `Tuple[str, int]` and `Tuple[bytes, int]` are two velo_lang_type_eq-
 * distinct types over ONE `velo_cgtup2_str_i64` (keying on the lang type
 * emitted that typedef and its _eq/_copy/_list_eq helpers twice, `conflicting
 * types`, uncompilable C out of an --emit-c that exits 0; `int`/`char`
 * positions collide the same way). Name-keyed dedup is EXACT, not merely safe:
 * every per-shape helper (_copy/_eq/_new/ _list_eq/_dict_eq) is byte-wise, and
 * tuple RENDERING is inline per recorded type at each print site, so the str
 * tuple still prints `"…"` and the bytes one `b"…"` (pinned:
 * native_bytes_tuple_shape_dedup). The nominal tokens (enum/struct/sum) embed
 * their instantiation-qualified C name, so a nominal difference is a name
 * difference too. The names compared are the ones emit_tup_cname writes
 * (tup_name_alloc), however long; only a shape with no name at all falls back
 * to velo_lang_type_eq (see the body). @p cg is read by the enum/struct token
 * arms (the user prefix). */
bool
tuple_shapes_same_cname(const cg_t *cg, const struct velo_lang_type *a,
                        const struct velo_lang_type *b)
{
    char *na = tup_name_alloc(cg, a);
    char *nb = tup_name_alloc(cg, b);
    bool same;
    if (na != NULL && nb != NULL) {
        same = strcmp(na, nb) == 0;
    } else {
        /* a shape with no name never reaches emission (emit_tup_cname
         * fails it), so either answer only keeps the walk going */
        same = velo_lang_type_eq(a, b);
    }
    free(na);
    free(nb);
    return same;
}

/* Dedup-add a heterogeneous tuple SHAPE into @p seen (identity = the
 * rendered C NAME, tuple_shapes_same_cname — NOT velo_lang_type_eq, see its
 * doc). True on success or duplicate; false (after cg_fail) past the
 * 16-shape cap. */
static bool
collect_tuple_shape(cg_t *cg, const struct velo_lang_type *t,
                    const struct velo_lang_type **seen, int *nseen,
                    const velo_ast_node_t *at)
{
    /* A tuple position is itself a by-value member of this shape's C struct,
     * so ITS typedef must precede this one: collect the inner
     * shapes first (post-order). */
    for (uint32_t i = 0; i < t->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
        if (pos != NULL && pos->kind == VELO_LT_TUPLE &&
            ctype_of_type(pos) == CT_TUPLE &&
            !collect_tuple_shape(cg, pos, seen, nseen, at)) {
            return false;
        }
    }
    for (int k = 0; k < *nseen; k++) {
        if (tuple_shapes_same_cname(cg, seen[k], t)) {
            return true;
        }
    }
    if (*nseen == VELO_CG_MAX_TUPLE_SHAPES) {
        cg_fail(cg, at, VELO_CG_UNSUPPORTED, "too many distinct tuple shapes");
        return false;
    }
    seen[(*nseen)++] = t;
    return true;
}

/* Walk @p n's subtree collecting every rtype whose classification is the
 * per-shape CT_TUPLE. Expression rtypes cover literals and reads; the decl
 * walk (below) covers signatures whose type never appears as an expression.
 */
typedef struct {
    cg_t *cg;
    const struct velo_lang_type **seen;
    int *nseen;
    bool *pair_src; /* per seen[] entry: a Dict merge's List source shape */
} collect_tuple_shapes_node_q_t;

static velo_ast_visit_t
collect_tuple_shapes_node_visit(const velo_ast_node_t *n, void *ctx)
{
    cg_t *cg = ((collect_tuple_shapes_node_q_t *)ctx)->cg;
    const struct velo_lang_type **seen =
        ((collect_tuple_shapes_node_q_t *)ctx)->seen;
    int *nseen = ((collect_tuple_shapes_node_q_t *)ctx)->nseen;
    bool *pair_src = ((collect_tuple_shapes_node_q_t *)ctx)->pair_src;
    if (cg->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->rtype != NULL && n->rtype->kind == VELO_LT_TUPLE &&
        ctype_of_type(n->rtype) == CT_TUPLE) {
        /* a shape outlives the bind that gave it its name */
        if (!collect_tuple_shape(cg, tsubst_deep(n->rtype), seen, nseen, n)) {
            return VELO_AST_VISIT_SKIP;
        }
    }
    /* A Dict merge's (or a shared Dict update's) List source names its pair
     * shape, and marks it for the `pair` helper, even when no expression has
     * it (an empty `[]`). */
    if ((call_is(n, VELO_AST_CALL_BUILTIN_DICT_BULK) ||
         call_is(n, VELO_AST_CALL_BUILTIN_SHARED_BULK)) &&
        n->items.count == 2 &&
        dict_pairs_shape(n->items.items[1]) == CG_DICT_PAIRS_SHAPE) {
        const struct velo_lang_type *lt =
            tsubst_resolve(n->items.items[1]->rtype);
        const struct velo_lang_type *et = tsubst_deep(lt->elem);
        if (!collect_tuple_shape(cg, et, seen, nseen, n)) {
            return VELO_AST_VISIT_SKIP;
        }
        for (int k = 0; k < *nseen; k++) {
            if (tuple_shapes_same_cname(cg, seen[k], et)) {
                pair_src[k] = true;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
collect_tuple_shapes_node(cg_t *cg, const velo_ast_node_t *n,
                          const struct velo_lang_type **seen, int *nseen,
                          bool *pair_src)
{
    collect_tuple_shapes_node_q_t q = {cg, seen, nseen, pair_src};
    (void)velo_ast_visit(n, collect_tuple_shapes_node_visit, &q);
}

/* True iff @p sd's own boundary-copy fn `velo_cguser_<sd>___I___copy` is
 * actually DEFINED somewhere in the program — the SAME test the struct
 * copy-function EMISSION loops (far below, beside emit_native_struct_copy) gate
 * on, so a caller here and that emitter can never disagree about which structs
 * get a copy fn. Read by emit_native_tuple_typedefs' per-shape `___I___copy`
 * helper (both its forward-declare loop and its call site) before naming or
 * calling the function: an extern handle (`sd->flag`, decl_is_extern's
 * struct half) crosses AS the raw pointer instead (byref_copy_kind's
 * ARG_COPY_NONE — no copy fn is ever emitted for one), and a struct that is
 * merely not struct_decl_boundary_copyable gets none either. Skipping
 * either case is safe — no REAL crossing ever reaches a tuple position
 * that fails this (ct_token_buf's own CT_STRUCT arm, which tup_cname_buf
 * shares for a tuple position, already refuses to name such a shape for
 * any boundary) — but the CALL must still not be EMITTED for it: a static
 * function that is declared and called but never defined is a hard
 * compile error under this project's cflags regardless of whether the
 * call site is ever reached at runtime (velo-reviewer finding, gitea
 * `Tuple[H, int]` with `H` holding a function-valued field is a legal
 * IN-TASK tuple position — H is simply not a boundary-copyable one — and
 * emitting the call unconditionally broke a program that must not lower
 * fine). */
static bool
tuple_pos_struct_copy_emitted(const cg_t *cg, const velo_ast_node_t *sd,
                              const struct velo_lang_type *pos)
{
    /* struct_is_extern_handle(sd) is decl_is_extern's struct-only half
     * (both read the identical `sdecl->flag`) — used here rather than
     * decl_is_extern itself only because decl_is_extern's own forward
     * declaration sits far below this function; the two can never
     * disagree on a STRUCT_DECL. Per instantiation, as
     * struct_copy_emitted_insts emits. */
    return sd != NULL && !struct_is_extern_handle(sd) &&
           struct_type_boundary_copyable(cg, pos);
}

/* Does struct position @p pos (decl @p sd) of a tuple shape copy through a
 * `__rec` worker? The one test cg_copy_value_push applies to a
 * struct capture (struct_is_graph_node_inst), asked only of a struct whose
 * copy fn is emitted at all. Read by the tuple `___I___copy___I___rec` helper
 * and its forward declaration. */
static bool
tuple_pos_struct_rec(const cg_t *cg, const velo_ast_node_t *sd,
                     const struct velo_lang_type *pos)
{
    bool generic = struct_decl_is_generic(sd);
    return struct_is_graph_node_inst(cg, sd, generic ? pos : NULL);
}

/* Is container position @p pos of a tuple shape NESTED: its
 * element is itself a List / Dict (`Dict[str, List[int]]`), which no flat
 * runtime dup deep-copies -- container_crosses_boundary_ok refuses it? The
 * shape copies it through a MINTED helper (the copy generator, codegen_copy.c)
 * under the caller's seen-map instead, so every inner container is re-minted
 * once. */
static bool
tup_pos_nested(const cg_t *cg, const struct velo_lang_type *pos)
{
    if (!tup_pos_copies(cg, pos)) {
        return false;
    }
    cg_ctype_t ect = ctype_of_type(tsubst_resolve(pos->elem));
    return container_c_type(ect) != NULL;
}

/* Does every container level of @p pos have a runtime dup that re-mints its
 * elements? Every element is a leaf (tuple_container_position_leaf_only) and
 * the innermost level passes container_crosses_boundary_ok (a Dict of str
 * values does not: its dup copies value slots raw). */
static bool
tup_pos_flat_dups(const cg_t *cg, const struct velo_lang_type *pos)
{
    pos = tsubst_resolve(pos);
    if (!tuple_container_position_leaf_only(pos)) {
        /* A struct / tuple element: no runtime dup re-mints it,
         * and container_crosses_boundary_ok would answer YES for a
         * boundary-copyable struct element -- whose flat dup copies the
         * element POINTERS raw. The position is never copied. */
        return false;
    }
    const struct velo_lang_type *e = tsubst_resolve(pos->elem);
    if (container_c_type(ctype_of_type(e)) != NULL) {
        return tup_pos_flat_dups(cg, e);
    }
    return container_crosses_boundary_ok(cg, pos);
}

/* Does container position @p pos of a tuple shape deep-copy in the shape's
 * `___I___copy` / `___I___copy___I___rec`? A flat leaf-element container
 * by its runtime dup (container_crosses_boundary_ok: re-mints every
 * element); a NESTED one (`Dict[str, List[int]]`) by the minted helper
 * (tup_pos_nested), and its innermost level must still re-mint
 * (tup_pos_flat_dups; a Dict of str values does not).
 * tuple_container_position_ok is the belt for both: it keeps every element a
 * leaf or a nested leaf container (never a struct, whose element would ask for
 * its own __rec helper). Read by both copy emitters and by
 * tuple_container_positions_cross_ok, so the three cannot drift. */
bool
tup_pos_copies(const cg_t *cg, const struct velo_lang_type *pos)
{
    return tup_pos_is_container(pos) && tuple_container_position_ok(pos) &&
           tup_pos_flat_dups(cg, pos);
}

/* How many container positions of tuple shape @p t (nested tuples included)
 * deep-copy in its `___I___copy` (tup_pos_copies)? Two or more may name
 * one container, so `___I___copy` runs the seen-map twin under a fresh map. */
static int
tup_container_copy_count(const cg_t *cg, const struct velo_lang_type *t,
                         bool *nested)
{
    int n = 0;
    for (uint32_t i = 0; i < t->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
        if (tup_pos_copies(cg, pos)) {
            n++;
            if (tup_pos_nested(cg, pos)) {
                *nested = true;
            }
        } else if (ctype_of_type(pos) == CT_TUPLE && pos->elems != NULL) {
            n += tup_container_copy_count(cg, pos, nested);
        }
    }
    return n;
}

/* emit shape @p t's three CONTAINER-of-tuples equality helpers —
 * `<shape>_list_eq` (a List), `<shape>_dict_eq` (a str-keyed Dict VALUE),
 * `<shape>_dict_ii_eq` (an int-keyed Dict VALUE) — beside its by-value `_eq`
 * (emit_native_tuple_typedefs' caller, only when eq_ok there). A container's
 * int64 slot holds this shape by POINTER (the MINT helper right below this
 * one mints exactly that), so `velo_cglist_i64_eq`'s raw slot compare would
 * compare ARENA ADDRESSES, not content — these three instead call the
 * shape's own by-value `_eq` on the DEREFERENCED pointers, the identical
 * shape cgobj.h's own str/float container-eq variants already take for a
 * per-element rule a raw slot compare gets wrong (velo_cglist_str_eq,
 * velo_cgdict_f64_eq, …) — just per-shape instead of fixed, since which `_eq`
 * to call varies by shape where theirs does not. No Set variant: a tuple is
 * unhashable, so Set[Tuple] never exists (the checker refuses it), and
 * emit_native_tuple_typedefs' caller likewise never emits one for Set[T]
 * generally, so this is not a gap relative to its own three. Each is a plain
 * length/key-driven walk, matching the SI/II dict `_eq` pair's own two-line
 * difference (velo_cgdict_find vs velo_cgdict_ii_find) — spelled out
 * separately rather than parameterised, the same posture cgobj.h's own
 * three-per-kind `_eq` family already takes for boilerplate this size. */
static void
emit_tuple_container_eq(cg_t *cg, const struct velo_lang_type *t)
{
    fputs("static inline bool\n", cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL
          "list_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b)\n{\n"
          "    if (velo__a->velo__len != velo__b->velo__len) {\n"
          "        return false;\n"
          "    }\n"
          "    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; "
          "velo__k++) {\n"
          "        if (!",
          cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL "eq(*(", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)velo__a->velo__items[velo__k], *(", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)velo__b->velo__items[velo__k])) {\n"
          "            return false;\n"
          "        }\n"
          "    }\n"
          "    return true;\n"
          "}\n\n",
          cg->out);
    fputs("static inline bool\n", cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL
          "dict_eq(velo_cgdict *velo__a, velo_cgdict *velo__b)\n{\n"
          "    if (velo__a->velo__len != velo__b->velo__len) {\n"
          "        return false;\n"
          "    }\n"
          "    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; "
          "velo__k++) {\n"
          "        int64_t velo__at = velo_cgdict_find(velo__b, "
          "(velo_cgstr *)velo__a->velo__keys[velo__k]);\n"
          "        if (velo__at < 0 || !",
          cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL "eq(*(", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)velo__a->velo__values[velo__k], *(", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)velo__b->velo__values[velo__at])) {\n"
          "            return false;\n"
          "        }\n"
          "    }\n"
          "    return true;\n"
          "}\n\n",
          cg->out);
    fputs("static inline bool\n", cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL
          "dict_ii_eq(velo_cgdict_ii *velo__a, velo_cgdict_ii *velo__b)\n{\n"
          "    if (velo__a->velo__len != velo__b->velo__len) {\n"
          "        return false;\n"
          "    }\n"
          "    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; "
          "velo__k++) {\n"
          "        int64_t velo__at = velo_cgdict_ii_find(velo__b, "
          "velo__a->velo__keys[velo__k]);\n"
          "        if (velo__at < 0 || !",
          cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL "eq(*(", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)velo__a->velo__values[velo__k], *(", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)velo__b->velo__values[velo__at])) {\n"
          "            return false;\n"
          "        }\n"
          "    }\n"
          "    return true;\n"
          "}\n\n",
          cg->out);
}

/* Position @p i (type @p pos) of a tuple shape's `___I___copy` (@p threaded
 * false) or `___I___copy___I___rec` (true): the copy generator's per-value copy
 * (cg_copy_value_push) of each position the shape deep-copies -- a str, a
 * nested tuple, a channel, a container tup_pos_copies admits, a struct whose
 * copy is emitted (tuple_pos_struct_copy_emitted), a registered function value,
 * a sum / protocol that crosses. Any other position stays as the by-value copy
 * of the tuple left it. */
static void
emit_tuple_pos_copy(cg_t *cg, const struct velo_lang_type *pos, uint32_t i,
                    bool threaded)
{
    cg_ctype_t pct = ctype_of_type(pos);
    bool copies;
    switch (pct) {
    case CT_STRING:
    case CT_TUPLE:
    case CT_CHAN: /* shared: velo_chan_copy_share counts it in an envelope */
        copies = true;
        break;
    case CT_STRUCT:
        copies = tuple_pos_struct_copy_emitted(cg, nominal_decl(pos), pos);
        break;
    case CT_FUNC:
        copies = fn_sig_index(cg, pos) >= 0;
        break;
    case CT_SUM:
    case CT_PROTOCOL:
        /* program_needs_proto_copy's tuple scan latches the definition */
        copies = cgproto_elem_type_crosses_boundary_ok(cg, pos);
        break;
    default:
        copies = tup_pos_copies(cg, pos);
        break;
    }
    if (!copies) {
        return;
    }
    char src[32];
    snprintf(src, sizeof src, "velo__t.velo__p%u", (unsigned)i);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "    %s = ", src));
    cg_copy_value_push(cg, seq, pos, pct, src, NULL, 0, threaded);
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_write(cg, seq);
}

/* The shape @p t's `pair` helper (tuple_shape_pair_ok): a Dict merge's List
 * element slot split into its key and value slots, each in the slot form a
 * dict value takes (lower_slot_store's spellings), a cell position minted in
 * @p velo__a (cgdict_bulk.h's velo_cgdict_pair_fn). Emitted only for a shape
 * some Dict merge's List source names (collect_tuple_shapes_node_visit). */
static void
emit_tuple_pair_helper(cg_t *cg, const struct velo_lang_type *t)
{
    fputs("static inline void\n", cg->out);
    emit_tup_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL
          "pair(velo_arena_t *velo__a, int64_t "
          "velo__e, int64_t *velo__k, int64_t *velo__v)\n{\n    const ",
          cg->out);
    emit_tup_cname(cg, t);
    fputs(" *velo__t = (const ", cg->out);
    emit_tup_cname(cg, t);
    fputs(" *)(uintptr_t)velo__e;\n    (void)velo__a;\n", cg->out);
    for (uint32_t i = 0; i < 2; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        fprintf(cg->out, "    *velo__%c = ", i == 0 ? 'k' : 'v');
        if (pct == CT_FLOAT) {
            fprintf(cg->out, "velo_cg_f64_to_slot(velo__t->velo__p%u)", i);
        } else if (pct == CT_TUPLE) {
            fputs("(int64_t)(uintptr_t)", cg->out);
            emit_tup_cname(cg, pos);
            fprintf(cg->out,
                    VELO_MANGLE_JOINT_INTERNAL
                    "new(velo__a, velo__t->velo__p%u)",
                    i);
        } else if (ct_is_cgproto(pct)) {
            fprintf(cg->out,
                    "(int64_t)(uintptr_t)velo_cgproto_cell(velo__a, "
                    "velo__t->velo__p%u)",
                    i);
        } else if (pct == CT_OPTIONAL) {
            /* a by-value `T | None` value: its minted cell, 0 for None */
            char oname[192];
            if (!opt_cname_buf(cg, pos, oname, sizeof oname)) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "a pair's optional position could not be named");
                return;
            }
            fprintf(cg->out,
                    "%s" VELO_MANGLE_JOINT_INTERNAL
                    "cell(velo__a, velo__t->velo__p%u)",
                    oname, i);
        } else if (ct_is_ptr(pct)) {
            fprintf(cg->out, "(int64_t)(uintptr_t)velo__t->velo__p%u", i);
        } else {
            fprintf(cg->out, "(int64_t)velo__t->velo__p%u", i);
        }
        fputs(";\n", cg->out);
    }
    fputs("}\n\n", cg->out);
}

/* Emit the per-program velo_cgtup_* typedefs (one per distinct heterogeneous
 * tuple shape; dedup by structural type identity), BEFORE the struct defs —
 * a struct FIELD may carry a shape by value. This order is still right now that
 * a position may BE a struct, but for a different and now load-bearing reason:
 * a struct position emits as `struct velo_user_P *`, and a pointer to an
 * incomplete struct tag is legal at file scope — the struct defs that follow
 * complete it. (The enums a shape may name are already defined above.) Each
 * typedef carries its static-inline per-shape `_eq` helper beside it (and,
 * for a shape a Dict merge's List source names, its `pair` helper; unused
 * ones are inert: static inline does not warn, the cgobj.h convention). The
 * shapes come from every task's and method's whole subtree (params and
 * annotations ride the decl tree), each signature's return type, AND every
 * struct's FIELD items (annotations + default exprs — a field-only shape
 * appears in no expression). */
void
emit_native_tuple_typedefs(cg_t *cg)
{
    const struct velo_lang_type *seen[VELO_CG_MAX_TUPLE_SHAPES];
    bool pair_src[VELO_CG_MAX_TUPLE_SHAPES] = {false};
    int nseen = 0;
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const velo_ast_node_t *fns1[1] = {d};
        const velo_ast_node_t *const *fns = fns1;
        size_t nfns = 1;
        if (d->kind == VELO_AST_STRUCT_DECL) {
            /* FIELD annotations first (their rtypes never appear as an
             * expression), then the methods below. */
            const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
            int count = struct_copy_insts(cg, d, insts);
            for (int k = 0; k < count && !cg->failed; k++) {
                struct tsubst_entry sub[2];
                int nsub = struct_inst_subst(d, insts[k], sub);
                tsubst_saved_t save = tsubst_bind(sub, nsub);
                for (size_t fi = 0; fi < d->items.count && !cg->failed; fi++) {
                    collect_tuple_shapes_node(cg, d->items.items[fi], seen,
                                              &nseen, pair_src);
                }
                tsubst_restore(save);
            }
            if (d->b == NULL) {
                continue;
            }
            fns = (const velo_ast_node_t *const *)d->b->items.items;
            nfns = d->b->items.count;
        } else if (d->kind == VELO_AST_ENUM_DECL) {
            /* An enum has no FIELD annotations to walk first —
             * its `items` are bare int-valued member IDENTs, never a shape —
             * only its methods can name a tuple shape. */
            if (d->b == NULL) {
                continue;
            }
            fns = (const velo_ast_node_t *const *)d->b->items.items;
            nfns = d->b->items.count;
        } else if (d->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        for (size_t f = 0; f < nfns && !cg->failed; f++) {
            const velo_ast_node_t *fn = fns[f];
            const struct velo_lang_type *frt = extern_velo_ret_type(fn);
            if (frt != NULL && frt->kind == VELO_LT_TUPLE &&
                ctype_of_type(frt) == CT_TUPLE) {
                if (!collect_tuple_shape(cg, frt, seen, &nseen, fn)) {
                    return;
                }
            }
            collect_tuple_shapes_node(cg, fn, seen, &nseen, pair_src);
        }
    }
    for (int k = 0; k < nseen && !cg->failed; k++) {
        const struct velo_lang_type *t = seen[k];
        fputs("typedef struct {\n", cg->out);
        for (uint32_t i = 0; i < t->nelems; i++) {
            const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
            fputs("    ", cg->out);
            /* mod 0: a SHAPE has no declaring module (unlike the eu block's
             * per-decl fn->mod_id), and no reachable position arm reads it —
             * an enum position qualifies itself via emit_enum_cname. */
            emit_native_type(cg, 0, ctype_of_type(pos),
                             pos != NULL ? pos->sdecl : NULL, pos);
            fprintf(cg->out, "velo__p%u;\n", (unsigned)i);
        }
        fputs("} ", cg->out);
        emit_tup_cname(cg, t);
        fputs(";\n\n", cg->out);
        /* `_eq` only for a shape every position of which `==` can compare.
         * Skipped rather than emitted-and-wrong for a struct position: the
         * arm below would compare POINTERS, which is not the VM's answer. A
         * gate that ever admitted such an `==` would then name a function
         * this program does not define — a loud compile error instead of a
         * silent backend divergence. Skipped, not cg_fail'd, because the
         * helper is emitted for EVERY shape the program mentions, most of
         * which are never compared. */
        bool eq_ok = tuple_shape_eq_ok(t);
        if (eq_ok) {
            for (uint32_t i = 0; i < t->nelems; i++) {
                const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
                if (nest_eq_needed(pos)) {
                    emit_nest_eq_once(cg, pos);
                }
            }
            fputs("static inline bool\n", cg->out);
            emit_tup_cname(cg, t);
            fputs(VELO_MANGLE_JOINT_INTERNAL "eq(", cg->out);
            emit_tup_cname(cg, t);
            fputs(" velo__a, ", cg->out);
            emit_tup_cname(cg, t);
            fputs(" velo__b)\n{\n    return ", cg->out);
            for (uint32_t i = 0; i < t->nelems; i++) {
                const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
                if (i > 0) {
                    fputs(" &&\n           ", cg->out);
                }
                cg_ctype_t pct = ctype_of_type(pos);
                if (pct == CT_STRING) {
                    /* a `str | None` position is the NULL-safe compare */
                    fprintf(cg->out, "%s(velo__a.velo__p%u, velo__b.velo__p%u)",
                            pos->nullable ? "velo_cgstr_opt_eq"
                                          : "velo_cgstr_eq",
                            (unsigned)i, (unsigned)i);
                } else if (pct == CT_OPTIONAL) {
                    emit_opt_cname(cg, pos);
                    fprintf(cg->out,
                            VELO_MANGLE_JOINT_INTERNAL
                            "eq(velo__a.velo__p%u, velo__b.velo__p%u)",
                            (unsigned)i, (unsigned)i);
                } else if (pct == CT_TUPLE) {
                    emit_tup_cname(cg, pos);
                    fprintf(cg->out,
                            VELO_MANGLE_JOINT_INTERNAL
                            "eq(velo__a.velo__p%u, velo__b.velo__p%u)",
                            (unsigned)i, (unsigned)i);
                } else if (pct == CT_SET_I64 || pct == CT_SET_STR) {
                    fprintf(cg->out, "%s(velo__a.velo__p%u, velo__b.velo__p%u)",
                            pct == CT_SET_STR ? "velo_cgset_str_eq"
                                              : "velo_cgset_eq",
                            (unsigned)i, (unsigned)i);
                } else if (tup_pos_is_container(pos)) {
                    /* A leaf-element List / Dict (tuple_position_eq_ok):
                     * the shared element dispatch's global-helper arm. */
                    char a_expr[32];
                    char b_expr[32];
                    (void)snprintf(a_expr, sizeof a_expr, "velo__a.velo__p%u",
                                   (unsigned)i);
                    (void)snprintf(b_expr, sizeof b_expr, "velo__b.velo__p%u",
                                   (unsigned)i);
                    emit_elem_eq_expr(cg, pos, a_expr, b_expr);
                } else {
                    /* int/bool/enum by value; float is a real double here, so
                     * `==` is IEEE — the VM's semantics ([nan] != [nan]). */
                    fprintf(cg->out, "velo__a.velo__p%u == velo__b.velo__p%u",
                            (unsigned)i, (unsigned)i);
                }
            }
            fputs(";\n}\n\n", cg->out);
            /* the container-of-this-shape variants, beside the
             * by-value one they call — see emit_tuple_container_eq's own
             * doc for why they exist and why there is no Set one. */
            emit_tuple_container_eq(cg, t);
        }
        /* The per-shape slot MINT: a container slot holds a shape by
         * POINTER (tuples are immutable, so the shared arena copy is
         * unobservable) — the store path allocates and copies, the read
         * path derefs back to the value. Inert unless a container stores
         * this shape. */
        fputs("static inline ", cg->out);
        emit_tup_cname(cg, t);
        fputs(" *\n", cg->out);
        emit_tup_cname(cg, t);
        fputs(VELO_MANGLE_JOINT_INTERNAL "new(velo_arena_t *velo__a, ",
              cg->out);
        emit_tup_cname(cg, t);
        fputs(" velo__v)\n{\n    ", cg->out);
        emit_tup_cname(cg, t);
        /* CHECKED. Unlike a struct, a tuple pointer has no
         * None spelling, so the OOM value is a function-local zeroed static of
         * this exact shape: the latch has fired and the enclosing statement's
         * fault edge ends the task, but whatever reads the slot before then
         * reads a real object instead of dereferencing NULL. Never written. */
        fputs(" *velo__p = velo_cgalloc(velo__a, sizeof *velo__p);\n"
              "    if (velo__p == NULL) {\n        static ",
              cg->out);
        emit_tup_cname(cg, t);
        /* Its container / str positions hold their singletons,
         * never NULL: a same-statement read of a position after
         * the latch reaches a real empty container. */
        fputs(" velo__oom = ", cg->out);
        emit_tuple_fault_init(cg, 0, t);
        fputs(";\n        return &velo__oom;\n    }\n"
              "    *velo__p = velo__v;\n    return velo__p;\n}\n\n",
              cg->out);
        if (pair_src[k] && tuple_shape_pair_ok(t)) {
            emit_tuple_pair_helper(cg, t);
        }
        /* The per-shape BOUNDARY COPY (value in, value out — the
         * velo_cgproto_copy shape): str positions re-mint into the
         * destination arena (a crossing region's) and a STRUCT position
         * whose OWN copy fn is actually emitted (tuple_pos_struct_copy_
         * emitted, above; ct_token_buf admits a struct token, which this
         * per-position walk shares via tup_cname_buf) deep-copies
         * through it; every OTHER position (including a struct whose own
         * copy fn is NOT emitted — an extern handle, which crosses as the
         * raw pointer unchanged per byref_copy_kind's ARG_COPY_NONE, or a
         * struct that is merely not boundary-copyable) rides the plain
         * by-value copy already in @p velo__t untouched, exactly like the
         * eu-result crossing's own scalar ok halves. This function is
         * emitted for EVERY collected shape regardless of whether a
         * boundary ever uses it (see this function's own opening doc
         * comment) — so "reaches this loop" is NOT the same fact as
         * "reaches a real crossing", and tuple_pos_struct_copy_emitted is
         * what tells the two apart: skipping a position whose copy fn does
         * not exist is required for the shape to even COMPILE, not merely
         * safe for the (possibly nonexistent) crossing that shape's own
         * naming gate (domain_await_ok / eu_cname_buf, via tup_cname_buf's
         * struct-position check) would refuse anyway (velo-reviewer
         * finding, `Tuple[H, int]` with `H` holding a
         * `Chan[int]` field is a legal IN-TASK-ONLY tuple position — H is
         * simply not boundary-copyable — and calling its nonexistent copy
         * fn unconditionally broke a program that must not lower fine).
         *
         * FORWARD-DECLARE each such STRUCT position's own
         * velo_cguser_<S>___I___copy before calling it below: this whole
         * function runs BEFORE the struct defs (this function's own
         * opening doc comment), let alone the struct COPY FUNCTIONS, which
         * are emitted far later beside the rest of the struct machinery —
         * so without this, the call below is a use before any declaration,
         * undefined behaviour C tolerates only by ACCIDENT (an implicit
         * `int()` declaration that the real, later definition then
         * conflicts with — caught by -Wimplicit-function-declaration,
         * fatal in this project's own compile flags). Two positions
         * sharing a struct (or two shapes sharing one) redeclare it
         * identically, which C allows. */
        for (uint32_t i = 0; i < t->nelems; i++) {
            const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
            if (ctype_of_type(pos) != CT_STRUCT) {
                continue;
            }
            const velo_ast_node_t *sd = nominal_decl(pos);
            if (!tuple_pos_struct_copy_emitted(cg, sd, pos)) {
                continue;
            }
            fputs("static struct ", cg->out);
            emit_struct_cname(cg, sd, pos);
            fputs(" *\n", cg->out);
            emit_copy_cname(cg, sd, pos);
            fputs("(velo_arena_t *, const struct ", cg->out);
            emit_struct_cname(cg, sd, pos);
            fputs(" *);\n", cg->out);
            if (tuple_pos_struct_rec(cg, sd, pos)) {
                /* The seen-map twin, read by `___I___copy___I___rec`. */
                fputs("static struct ", cg->out);
                emit_struct_cname(cg, sd, pos);
                fputs(" *\n", cg->out);
                emit_copy_cname(cg, sd, pos);
                fputs(VELO_MANGLE_JOINT_INTERNAL
                      "rec(velo_arena_t *, const struct ",
                      cg->out);
                emit_struct_cname(cg, sd, pos);
                fputs(" *, velo_cgdict_ii *);\n", cg->out);
            }
        }
        /* Two or more container positions (nested tuples included), or a
         * nested-container position: `___I___copy` is the seen-map twin
         * under a FRESH map, so one container named by two positions copies
         * ONCE, as the VM keeps it (a tuple crossing's only second path is
         * itself). The twin is forward-declared; its body is emitted right
         * below. */
        bool has_nested = false;
        bool via_rec =
            tup_container_copy_count(cg, t, &has_nested) >= 2 || has_nested;
        for (uint32_t i = 0; i < t->nelems; i++) {
            const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
            if (tup_pos_nested(cg, pos)) {
                /* the one minted copy generator (CROSSING: a
                 * tuple's `___I___copy` serves the crossings). */
                emit_copy_minted(cg, pos, CG_COPY_CROSSING);
            }
        }
        if (via_rec) {
            fputs("static inline ", cg->out);
            emit_tup_cname(cg, t);
            fputc('\n', cg->out);
            emit_tup_cname(cg, t);
            fputs(VELO_MANGLE_JOINT_INTERNAL "copy" VELO_MANGLE_JOINT_INTERNAL
                                             "rec(velo_arena_t *, ",
                  cg->out);
            emit_tup_cname(cg, t);
            fputs(", velo_cgdict_ii *);\n", cg->out);
        }
        fputs("static inline ", cg->out);
        emit_tup_cname(cg, t);
        fputc('\n', cg->out);
        emit_tup_cname(cg, t);
        fputs(VELO_MANGLE_JOINT_INTERNAL "copy(velo_arena_t *velo__arena, ",
              cg->out);
        emit_tup_cname(cg, t);
        fputs(" velo__t)\n{\n", cg->out);
        if (via_rec) {
            fputs("    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                  "velo__arena, (const int64_t *)0, (const int64_t *)0, 0);\n"
                  "    return ",
                  cg->out);
            emit_tup_cname(cg, t);
            fputs(VELO_MANGLE_JOINT_INTERNAL
                  "copy" VELO_MANGLE_JOINT_INTERNAL
                  "rec(velo__arena, velo__t, velo__seen);\n}\n\n",
                  cg->out);
        } else {
            for (uint32_t i = 0; i < t->nelems; i++) {
                emit_tuple_pos_copy(cg, tsubst_resolve(t->elems[i]), i, false);
            }
            fputs("    return velo__t;\n}\n\n", cg->out);
        }
        /* The seen-map twin: the SAME per-position copy threading the
         * CALLER's map, so a struct, record or container reachable both
         * inside this tuple and through another capture of one closure
         * copies ONCE, as the VM's cow_map keeps it. Read by a lambda's
         * capture copy (cg_copy_value_push); a spawn arg / await result
         * tuple has no second path and uses `___I___copy`. */
        fputs("static inline ", cg->out);
        emit_tup_cname(cg, t);
        fputc('\n', cg->out);
        emit_tup_cname(cg, t);
        fputs(VELO_MANGLE_JOINT_INTERNAL "copy" VELO_MANGLE_JOINT_INTERNAL
                                         "rec(velo_arena_t *velo__arena, ",
              cg->out);
        emit_tup_cname(cg, t);
        fputs(" velo__t, velo_cgdict_ii *velo__seen)\n{\n", cg->out);
        for (uint32_t i = 0; i < t->nelems; i++) {
            emit_tuple_pos_copy(cg, tsubst_resolve(t->elems[i]), i, true);
        }
        fputs("    return velo__t;\n}\n\n", cg->out);
    }
}
