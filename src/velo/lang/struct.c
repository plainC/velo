/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file struct.c
 * @brief domain.velo struct instances, their interned layouts + the per-run
 *        pool (see struct.h).
 */

#include "velo/lang/struct.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"    /* VELO_ARENA_POISON/UNPOISON, velo_max_align_t */
#include "velo/lang/ast.h" /* the STRUCT_DECL's FIELD rtypes + type params */
#include "velo/lang/bytecode.h" /* a frame layout's VM slot kinds */
#include "velo/lang/meta.h"     /* velo_lang_meta_align (`@align[N]`) */
#include "velo/lang/slot.h"
#include "velo/lang/type.h" /* velo_lang_type_absorbs_none */
#include "velo/memory_budget.h"
#include "velo/memstats.h"
#include "velo/task_stdio.h" /* velo_task_memory_budget_running */
#include "velo/text_out.h"

/* ---------------------------------------------------------------------- *
 * Layouts
 * ---------------------------------------------------------------------- */

/* The argument @p targs binds to @p decl's type parameter @p var, or NULL
 * (unresolved, or a var that is not the decl's own). */
static const velo_lang_type_t *
field_param_arg(const velo_ast_node_t *decl, const velo_lang_type_t *var,
                const velo_lang_type_t *const *targs, size_t ntargs)
{
    const velo_ast_node_t *params = decl->c;
    for (size_t j = 0; params != NULL && j < params->items.count; j++) {
        if (params->items.items[j] == var->sdecl) {
            return j < ntargs ? targs[j] : NULL;
        }
    }
    return NULL;
}

/* The kind of field @p i of @p decl under the instantiation @p targs: the
 * FIELD's recorded rtype through slot.h's one rule, a type PARAMETER
 * substituted by its argument (unresolved -> VELO_LT_VAR, a cell). This is
 * the compile-time twin of vm.c's run-time subst_field_rtype, for the KIND
 * only -- a nested parameter (`List[T]`) does not change the field's kind. */
static velo_lang_type_kind_t
field_kind(const velo_ast_node_t *decl, size_t i,
           const velo_lang_type_t *const *targs, size_t ntargs)
{
    const velo_lang_type_t *raw = decl->items.items[i]->rtype;
    /* every field is recorded, an ambient error struct's included (gitea
     * the checker stamps its fields where it mints it) */
    assert(raw != NULL && "an unrecorded struct field type");
    if (raw->kind == VELO_LT_OPTIONAL && raw->elem != NULL &&
        raw->elem->kind == VELO_LT_VAR) {
        /* a `T | None` field is its argument's kind when the argument
         * absorbs the None (a str, an optional), else the optional's cell */
        const velo_lang_type_t *arg =
            field_param_arg(decl, raw->elem, targs, ntargs);
        return velo_lang_type_absorbs_none(arg)
                   ? velo_lang_slot_kind_of_type(arg)
                   : VELO_LT_OPTIONAL;
    }
    if (raw->kind != VELO_LT_VAR) {
        return velo_lang_slot_kind_of_type(raw);
    }
    const velo_ast_node_t *params = decl->c;
    for (size_t j = 0; params != NULL && j < params->items.count; j++) {
        if (params->items.items[j] == raw->sdecl) {
            return j < ntargs && targs[j] != NULL
                       ? velo_lang_slot_kind_of_type(targs[j])
                       : VELO_LT_VAR;
        }
    }
    return VELO_LT_VAR; /* a var that is not the decl's own: unresolved */
}

/* ---- the field's resolved static type (deepcopy's walk, S3) ------------ */

/* Does @p t name a type variable anywhere (kind, element/key, or a tuple's
 * position vector)? The subst-ability probe for field_rtype. */
static bool
rtype_has_var(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return false;
    }
    if (t->kind == VELO_LT_VAR || rtype_has_var(t->elem) ||
        rtype_has_var(t->key)) {
        return true;
    }
    if (t->kind == VELO_LT_TUPLE && t->elems != NULL) {
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (rtype_has_var(t->elems[i])) {
                return true;
            }
        }
    }
    return false;
}

/* A fresh type node owned by @p L (freed with the table). NULL on OOM. */
static velo_lang_type_t *
layout_type_new(velo_lang_struct_layout_t *L)
{
    velo_lang_type_t **grown = (velo_lang_type_t **)realloc(
        (void *)L->owned_types, (L->nowned_types + 1) * sizeof(*grown));
    if (grown == NULL) {
        return NULL;
    }
    L->owned_types = grown;
    velo_lang_type_t *n = malloc(sizeof(*n));
    if (n == NULL) {
        return NULL;
    }
    L->owned_types[L->nowned_types++] = n;
    return n;
}

/* Resolve a field's raw rtype @p raw (which may name @p decl's type params as
 * VELO_LT_VAR) into a concrete type under the instantiation @p targs (param
 * order): a bare var is its argument itself (no allocation); a var-bearing
 * container/struct type gets a substituted copy owned by @p L; a fully
 * concrete type is returned as-is. NULL (unresolved var / missing arg / a var
 * inside a tuple's position vector / OOM) means "cannot be named": the deep
 * copy of that field reads the value's own tag, correct, just tag-directed.
 * This was vm.c's run-time subst_field_rtype until S3; it runs once per
 * layout now. */
static const velo_lang_type_t *
field_rtype(velo_lang_struct_layout_t *L, const velo_ast_node_t *decl,
            const velo_lang_type_t *raw, const velo_lang_type_t *const *targs,
            size_t ntargs)
{
    if (raw == NULL) {
        return NULL;
    }
    if (raw->kind == VELO_LT_VAR) {
        const velo_ast_node_t *params = decl->c;
        for (size_t j = 0; params != NULL && j < params->items.count; j++) {
            if (params->items.items[j] == raw->sdecl) {
                return j < ntargs ? targs[j] : NULL;
            }
        }
        return NULL; /* a var that is not the decl's own: unresolved */
    }
    if (raw->kind == VELO_LT_TUPLE && raw->elems != NULL) {
        /* A type param inside the POSITION VECTOR (`Tuple[T, str]`) cannot
         * be substituted here (the layout owns nodes, not arrays): the whole
         * field is tag-directed. A fully concrete vector flows through. */
        for (uint32_t i = 0; i < raw->nelems; i++) {
            if (rtype_has_var(raw->elems[i])) {
                return NULL;
            }
        }
    }
    const velo_lang_type_t *se =
        raw->elem != NULL ? field_rtype(L, decl, raw->elem, targs, ntargs)
                          : NULL;
    const velo_lang_type_t *sk =
        raw->key != NULL ? field_rtype(L, decl, raw->key, targs, ntargs) : NULL;
    if (se == raw->elem && sk == raw->key) {
        return raw; /* fully concrete: the checker's own node */
    }
    if ((raw->elem != NULL && se == NULL) || (raw->key != NULL && sk == NULL)) {
        return NULL; /* a nested var did not resolve (or OOM) */
    }
    if (raw->kind == VELO_LT_OPTIONAL && se != NULL &&
        velo_lang_type_absorbs_none(se)) {
        /* `T | None` at a T that absorbs the None (field_kind): the
         * argument itself, a niche payload marked as the checker marks it */
        if (se->kind == VELO_LT_OPTIONAL || se->nullable ||
            !velo_lang_type_rides_null_niche(se)) {
            return se;
        }
        velo_lang_type_t *m = layout_type_new(L);
        if (m == NULL) {
            return NULL;
        }
        *m = *se;
        m->nullable = true;
        return m;
    }
    velo_lang_type_t *n = layout_type_new(L);
    if (n == NULL) {
        return NULL; /* OOM: tag-directed */
    }
    *n = *raw;
    n->elem = se;
    n->key = sk;
    if (n->kind == VELO_LT_TUPLE) {
        /* The substituted copy's `elem` is now concrete, but the borrowed
         * position vector still names the raw VAR (`Tuple[T, T]`): drop it
         * so consumers fall back to the (uniform) `elem`, never a stale
         * VAR. */
        n->elems = NULL;
        n->nelems = 0;
    }
    return n;
}

/* A fresh layout of @p nfields fields tagged @p decl, appended to @p tab;
 * its kinds/offsets/ftypes arrays are handed back MUTABLE (the layout's own
 * pointers are const: a reader never writes them) for the builder to fill
 * before layout_finish. NULL on OOM (nothing appended). */
static velo_lang_struct_layout_t *
layout_alloc(velo_lang_struct_layouts_t *tab, const velo_ast_node_t *decl,
             size_t nfields, velo_lang_type_kind_t **kinds_out,
             uint32_t **offsets_out, const velo_lang_type_t ***ftypes_out)
{
    if (tab->count == tab->cap) {
        size_t newcap = tab->cap == 0 ? 8 : tab->cap * 2;
        velo_lang_struct_layout_t **grown =
            (velo_lang_struct_layout_t **)realloc((void *)tab->items,
                                                  newcap * sizeof(*grown));
        if (grown == NULL) {
            return NULL;
        }
        tab->items = grown;
        tab->cap = newcap;
    }
    velo_lang_struct_layout_t *L = calloc(1, sizeof(*L));
    velo_lang_type_kind_t *kinds =
        nfields > 0 ? calloc(nfields, sizeof(*kinds)) : NULL;
    uint32_t *offsets = nfields > 0 ? calloc(nfields, sizeof(*offsets)) : NULL;
    /* A pointer-to-pointer array: cast explicitly (tidy flags a multilevel
     * void* -> T** conversion), as the other pools do. */
    const velo_lang_type_t **ftypes =
        nfields > 0
            ? (const velo_lang_type_t **)calloc(nfields, sizeof(*ftypes))
            : NULL;
    if (L == NULL ||
        (nfields > 0 && (kinds == NULL || offsets == NULL || ftypes == NULL))) {
        free(L);
        free(kinds);
        free(offsets);
        free((void *)ftypes);
        return NULL;
    }
    L->decl = decl;
    L->nfields = (uint32_t)nfields;
    L->kinds = kinds;
    L->offsets = offsets;
    L->ftypes = ftypes;
    *kinds_out = kinds;
    *offsets_out = offsets;
    *ftypes_out = ftypes;
    tab->items[tab->count++] = L;
    return L;
}

/* A struct body's natural alignment: every slot is an 8-byte word (an inline
 * cell two of them), so `slots` sits on an 8-byte boundary unless the decl's
 * `@align[N]` asks for more. */
#define STRUCT_SLOT_ALIGN 8u

/* The slots' alignment for @p decl: a slot is an 8-byte word, raised to the
 * decl's `@align[N]` when that is stricter -- native puts `_Alignas(N)` on
 * member 0 (codegen_struct.c struct_requested_align / the struct def), which
 * aligns the record and rounds its size. A malformed `@align` cannot reach a
 * compiled program (the checker rejects it), so a failed read is "none". */
static uint32_t
layout_align(const velo_ast_node_t *decl)
{
    uint32_t want = 0;
    if (decl != NULL) {
        velo_lang_eval_diag_t d = {0};
        (void)velo_lang_meta_align(decl, &want, &d);
    }
    return want > STRUCT_SLOT_ALIGN ? want : STRUCT_SLOT_ALIGN;
}

/* Whether a field of static kind @p kind is a bare 8-byte SCALAR -- a value
 * that owns and points at nothing, so its slot copies by memcpy
 * (velo_lang_struct_layout_memcpyable). */
static bool
kind_is_bare_scalar(velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_CHAR:
    case VELO_LT_ENUM:
        return true;
    default:
        return false;
    }
}

/* Lay the fields out by the slot rule once `kinds` is final: 8 bytes per
 * bare field, 16 per cell (DEC-560-1 (a) / -3 (a)), in declaration order,
 * the size rounded up to the alignment (`@align` honoured).
 * @p offsets is the layout's own array, still mutable here. */
static void
layout_finish(velo_lang_struct_layout_t *L, uint32_t *offsets)
{
    uint32_t off = 0;
    bool all_scalar = L->typed;
    for (uint32_t i = 0; i < L->nfields; i++) {
        offsets[i] = off;
        off += velo_lang_slot_is_cell(L->kinds[i]) ? 16u : 8u;
        all_scalar = all_scalar && kind_is_bare_scalar(L->kinds[i]);
    }
    L->all_scalar = all_scalar;
    L->align = layout_align(L->decl);
    L->size = (off + L->align - 1u) & ~(L->align - 1u);
}

static bool
targs_same(const velo_lang_struct_layout_t *L,
           const velo_lang_type_t *const *targs, size_t ntargs)
{
    if (L->ntargs != ntargs) {
        return false;
    }
    for (size_t j = 0; j < ntargs; j++) {
        if (!velo_lang_type_eq(L->targs[j], targs[j])) {
            return false;
        }
    }
    return true;
}

const velo_lang_struct_layout_t *
velo_lang_struct_layouts_intern(velo_lang_struct_layouts_t *tab,
                                const velo_ast_node_t *decl,
                                const velo_lang_type_t *const *targs,
                                size_t ntargs)
{
    assert(decl != NULL && decl->kind == VELO_AST_STRUCT_DECL);
    if (ntargs > VELO_LANG_STRUCT_MAX_TPARAMS) {
        ntargs = VELO_LANG_STRUCT_MAX_TPARAMS;
    }
    for (size_t k = 0; k < tab->count; k++) {
        velo_lang_struct_layout_t *L = tab->items[k];
        if (L->decl == decl && L->typed && targs_same(L, targs, ntargs)) {
            return L;
        }
    }
    velo_lang_type_kind_t *kinds;
    uint32_t *offsets;
    const velo_lang_type_t **ftypes;
    velo_lang_struct_layout_t *L =
        layout_alloc(tab, decl, decl->items.count, &kinds, &offsets, &ftypes);
    if (L == NULL) {
        return NULL;
    }
    L->typed = true;
    L->ntargs = (uint8_t)ntargs;
    for (size_t j = 0; j < ntargs; j++) {
        L->targs[j] = targs[j];
    }
    for (uint32_t i = 0; i < L->nfields; i++) {
        kinds[i] = field_kind(decl, i, targs, ntargs);
        ftypes[i] =
            field_rtype(L, decl, decl->items.items[i]->rtype, targs, ntargs);
    }
    layout_finish(L, offsets);
    return L;
}

const velo_lang_struct_layout_t *
velo_lang_struct_layouts_intern_kinds(velo_lang_struct_layouts_t *tab,
                                      const velo_ast_node_t *decl,
                                      const velo_lang_type_kind_t *kinds_in)
{
    assert(decl != NULL && decl->kind == VELO_AST_STRUCT_DECL);
    size_t nfields = decl->items.count;
    for (size_t k = 0; k < tab->count; k++) {
        const velo_lang_struct_layout_t *L = tab->items[k];
        if (L->decl != decl || L->lambda != NULL || L->frame != NULL ||
            !L->typed || L->ntargs != 0 || L->nfields != nfields) {
            continue;
        }
        bool same = true;
        for (size_t i = 0; i < nfields && same; i++) {
            same = L->kinds[i] == kinds_in[i];
        }
        if (same) {
            return L;
        }
    }
    velo_lang_type_kind_t *kinds;
    uint32_t *offsets;
    const velo_lang_type_t **ftypes;
    velo_lang_struct_layout_t *L =
        layout_alloc(tab, decl, nfields, &kinds, &offsets, &ftypes);
    if (L == NULL) {
        return NULL;
    }
    L->typed = true; /* the kinds are the caller's, resolved statically */
    for (uint32_t i = 0; i < L->nfields; i++) {
        kinds[i] = kinds_in[i];
        ftypes[i] = NULL; /* by the bare kind: the deep copy's NULL arm */
    }
    layout_finish(L, offsets);
    return L;
}

const velo_lang_struct_layout_t *
velo_lang_struct_layouts_cells(velo_lang_struct_layouts_t *tab, size_t nfields)
{
    for (size_t k = 0; k < tab->count; k++) {
        const velo_lang_struct_layout_t *L = tab->items[k];
        if (L->decl == NULL && L->lambda == NULL && L->frame == NULL &&
            !L->typed && L->nfields == nfields) {
            return L;
        }
    }
    velo_lang_type_kind_t *kinds;
    uint32_t *offsets;
    const velo_lang_type_t **ftypes;
    velo_lang_struct_layout_t *L =
        layout_alloc(tab, NULL, nfields, &kinds, &offsets, &ftypes);
    if (L == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < L->nfields; i++) {
        kinds[i] = VELO_LT_ANY;
        ftypes[i] = NULL; /* tag-directed: no rtype read */
    }
    layout_finish(L, offsets);
    return L;
}

const velo_lang_struct_layout_t *
velo_lang_struct_layouts_find(const velo_lang_struct_layouts_t *tab,
                              const velo_ast_node_t *decl)
{
    for (size_t k = 0; k < tab->count; k++) {
        const velo_lang_struct_layout_t *L = tab->items[k];
        if (L->decl == decl && L->lambda == NULL && L->frame == NULL &&
            L->ntargs == 0) {
            return L;
        }
    }
    return NULL;
}

/* Whether two capture types are the same: both unrecorded, or structurally
 * equal (velo_lang_type_eq). */
static bool
capture_type_same(const velo_lang_type_t *a, const velo_lang_type_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return velo_lang_type_eq(a, b);
}

const velo_lang_struct_layout_t *
velo_lang_capture_layouts_intern(velo_lang_struct_layouts_t *tab,
                                 const velo_ast_node_t *lambda,
                                 const velo_lang_type_t *const *types,
                                 size_t ncaps)
{
    assert(lambda != NULL && lambda->kind == VELO_AST_LAMBDA);
    assert(ncaps > 0 && "a capture-less value has no layout");
    for (size_t k = 0; k < tab->count; k++) {
        const velo_lang_struct_layout_t *L = tab->items[k];
        if (L->lambda != lambda || L->nfields != ncaps) {
            continue;
        }
        bool same = true;
        for (size_t i = 0; same && i < ncaps; i++) {
            same = capture_type_same(L->ftypes[i], types[i]);
        }
        if (same) {
            return L;
        }
    }
    velo_lang_type_kind_t *kinds;
    uint32_t *offsets;
    const velo_lang_type_t **ftypes;
    velo_lang_struct_layout_t *L =
        layout_alloc(tab, NULL, ncaps, &kinds, &offsets, &ftypes);
    if (L == NULL) {
        return NULL;
    }
    L->lambda = lambda;
    L->typed = true; /* the kinds are the capture types' (slot.h's rule) */
    for (uint32_t i = 0; i < L->nfields; i++) {
        kinds[i] = velo_lang_slot_kind_of_type(types[i]);
        ftypes[i] = types[i];
    }
    layout_finish(L, offsets);
    return L;
}

const velo_lang_struct_layout_t *
velo_lang_frame_layouts_intern(velo_lang_struct_layouts_t *tab,
                               const velo_ast_node_t *gen,
                               const uint8_t *row_kinds, size_t nrows)
{
    assert(gen != NULL);
    size_t nfields = 0;
    for (size_t r = 0; r < nrows; r++) {
        if (row_kinds[r] == VELO_VM_KIND_HI) {
            /* a HI row is the second slot of the cell row before it */
            if (r == 0 || row_kinds[r - 1] == VELO_VM_KIND_HI) {
                return NULL;
            }
            continue;
        }
        nfields++;
    }
    for (size_t k = 0; k < tab->count; k++) {
        const velo_lang_struct_layout_t *L = tab->items[k];
        if (L->frame != gen || L->nfields != nfields ||
            L->size != nrows * sizeof(int64_t)) {
            continue;
        }
        /* One decl compiles once per generic instantiation (compiler.c's
         * specializations): the row kinds are the key's second half. */
        bool same = true;
        size_t f = 0;
        for (size_t r = 0; same && r < nrows; r++) {
            if (row_kinds[r] != VELO_VM_KIND_HI) {
                same = L->offsets[f] == r * sizeof(int64_t) &&
                       L->kinds[f] == (velo_lang_type_kind_t)row_kinds[r];
                f++;
            }
        }
        if (same) {
            return L;
        }
    }
    velo_lang_type_kind_t *kinds;
    uint32_t *offsets;
    const velo_lang_type_t **ftypes;
    velo_lang_struct_layout_t *L =
        layout_alloc(tab, NULL, nfields, &kinds, &offsets, &ftypes);
    if (L == NULL) {
        return NULL;
    }
    L->frame = gen;
    L->typed = true; /* the kinds are the rows' own (bytecode.h) */
    /* The offsets are the ROWS' (a field's first slot * 8): the width is
     * the table's own fact (a cell row has its HI twin), not a rule over
     * the kind -- slot.h would call the VM-only GEN code a cell. */
    size_t f = 0;
    bool all_scalar = true;
    for (size_t r = 0; r < nrows; r++) {
        if (row_kinds[r] != VELO_VM_KIND_HI) {
            kinds[f] = (velo_lang_type_kind_t)row_kinds[r];
            offsets[f] = (uint32_t)(r * sizeof(int64_t));
            ftypes[f] = NULL; /* never deep-copied by type */
            all_scalar =
                all_scalar &&
                (r + 1 >= nrows || row_kinds[r + 1] != VELO_VM_KIND_HI) &&
                kind_is_bare_scalar(kinds[f]);
            f++;
        }
    }
    L->all_scalar = all_scalar;
    L->align = STRUCT_SLOT_ALIGN;
    L->size = (uint32_t)(nrows * sizeof(int64_t));
    return L;
}

void
velo_lang_struct_layouts_free(velo_lang_struct_layouts_t *tab)
{
    if (tab == NULL) {
        return;
    }
    for (size_t k = 0; k < tab->count; k++) {
        velo_lang_struct_layout_t *L = tab->items[k];
        for (uint32_t t = 0; t < L->nowned_types; t++) {
            free(L->owned_types[t]);
        }
        free((void *)L->owned_types);
        free((void *)L->ftypes);
        free((void *)L->kinds);
        free((void *)L->offsets);
        free(L);
    }
    free((void *)tab->items);
    tab->items = NULL;
    tab->count = 0;
    tab->cap = 0;
}

uint32_t
velo_lang_struct_layout_nvar(const velo_lang_struct_layout_t *layout)
{
    uint32_t n = 0;
    if (!layout->typed) {
        return 0;
    }
    for (uint32_t i = 0; i < layout->nfields; i++) {
        n += layout->kinds[i] == VELO_LT_VAR ? 1u : 0u;
    }
    return n;
}

/* ---------------------------------------------------------------------- *
 * Debug checks
 * ---------------------------------------------------------------------- */

#ifndef NDEBUG
/* The decl's name for a diagnostic, or "<untagged>". */
static void
struct_name(const struct velo_lang_struct *s, const char **text, int *len)
{
    const velo_ast_node_t *decl = s->layout->decl;
    *text = decl != NULL ? decl->text : "<untagged>";
    *len = decl != NULL ? (int)decl->text_len : 10;
}

void
velo_lang_struct_check_store(const struct velo_lang_struct *s, size_t i,
                             velo_lang_cell_t c)
{
    velo_lang_type_kind_t stamp = s->layout->kinds[i];
    velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(c);
    if (!velo_lang_slot_admits(stamp, tag)) {
        const char *name;
        int len;
        struct_name(s, &name, &len);
        velo_text_printf(
            stderr,
            "velo: internal error: field %zu of struct %.*s (static kind "
            "%d) stored a value tagged %d (gitea #560 S1, DEC-560-2)\n",
            i, len, name, (int)stamp, (int)tag);
        abort();
    }
}

void
velo_lang_struct_check_site(const struct velo_lang_struct *s, size_t i,
                            velo_lang_type_kind_t site_kind)
{
    velo_lang_type_kind_t stamp = s->layout->kinds[i];
    if (stamp == site_kind || velo_lang_slot_is_cell(stamp) ||
        velo_lang_slot_is_cell(site_kind)) {
        return;
    }
    const char *name;
    int len;
    struct_name(s, &name, &len);
    velo_text_printf(
        stderr,
        "velo: internal error: field %zu of struct %.*s: the object's "
        "layout says kind %d, the access site says kind %d (gitea #560 "
        "S2, DEC-560-2 (c))\n",
        i, len, name, (int)stamp, (int)site_kind);
    abort();
}
#endif

/* ---------------------------------------------------------------------- *
 * Objects + the pool
 * ---------------------------------------------------------------------- */

/* One chunk of the pool's arena. Its payload follows the header; a chunk's
 * position range is [base, base + size). */
struct velo_lang_struct_chunk {
    velo_lang_struct_chunk_t *next; /* minting order; kept across a rewind */
    velo_lang_struct_chunk_t *prev; /* a rewind walks back from `current` */
    size_t base;                    /* the pool position of data[0] */
    size_t size;                    /* payload bytes */
    size_t used;                    /* bytes bumped so far */
    /* The memory budget the payload is charged to, a reference or NULL
     * (velo/memory_budget.h): credited back when the chunk is freed. */
    velo_memory_budget_t *budget;
    velo_max_align_t data[]; /* the payload */
};

/* Free @p c, crediting the budget it was charged to. */
static void
chunk_free(velo_lang_struct_chunk_t *c)
{
    /* Addressable again before the allocator takes it back (a rewind or a
     * fresh chunk may have poisoned it; ASan builds only). */
    VELO_ARENA_UNPOISON(c->data, c->size);
    velo_memory_budget_credit(c->budget, (int64_t)c->size);
    velo_memory_budget_release(c->budget);
    free(c);
}

/* Charge kept chunk @p c to the running task's budget, crediting the one it
 * carries: a chunk is paid for by whoever fills it. False when that budget
 * refuses. */
static bool
chunk_retag(velo_lang_struct_chunk_t *c)
{
    velo_memory_budget_t *budget = velo_task_memory_budget_running();
    if (c->budget == budget) {
        return true;
    }
    if (!velo_memory_budget_charge(budget, (int64_t)c->size)) {
        return false;
    }
    velo_memory_budget_credit(c->budget, (int64_t)c->size);
    velo_memory_budget_release(c->budget);
    c->budget = velo_memory_budget_retain(budget);
    return true;
}

/* The first chunk's payload, doubled per new chunk up to the ceiling: a
 * pool that mints one or two structs reserves 128 bytes, one that mints a
 * million reaches 256 KiB chunks (~128 mallocs for 32 MB of Points). Small
 * on purpose: EVERY by-reference crossing envelope (a
 * channel send, a spawn result in flight) owns a pool for its one copy, so
 * a 1 KiB minimum cost 1M in-flight 4-field structs 1.28 GB against ~408 MB
 * (tests/rss/struct_chan_inflight_1m.velo); a big pool pays three more
 * doublings. */
#define STRUCT_CHUNK_MIN ((size_t)128)
#define STRUCT_CHUNK_MAX ((size_t)256 * 1024)

/* Under ASan every object is followed by a poisoned gap, so an overrun of a
 * body (a wrong offset) is reported as it was when each body was its own
 * heap block; zero otherwise (the arena's whole point is adjacency). */
#if VELO_ARENA_ASAN
#define STRUCT_REDZONE ((size_t)16)
#else
#define STRUCT_REDZONE ((size_t)0)
#endif

static char *
chunk_bytes(velo_lang_struct_chunk_t *c)
{
    return (char *)c->data;
}

/* Where an object of @p hdr header bytes and a @p size-byte body on an
 * @p align boundary lands in @p c (its header address), or NULL when it
 * does not fit in what is left; @p end_out is its end offset in the chunk
 * (redzone included). The SLOTS go on the boundary, so the header sits just
 * below it. A struct's header is two words, a function value's three
 * (closure.h); both bodies are slot runs laid out by a layout record. */
static void *
chunk_fit(velo_lang_struct_chunk_t *c, size_t hdr, size_t size, size_t align,
          size_t *end_out)
{
    const uintptr_t a = (uintptr_t)align;
    uintptr_t at = (uintptr_t)(chunk_bytes(c) + c->used) + hdr;
    uintptr_t slots = (at + a - 1u) & ~(a - 1u);
    size_t end =
        (size_t)(slots - (uintptr_t)chunk_bytes(c)) + size + STRUCT_REDZONE;
    if (end > c->size) {
        return NULL;
    }
    *end_out = end;
    return (void *)(slots - hdr);
}

/* A fresh EMPTY chunk with room for an object of @p layout whatever the
 * padding, linked after @p pool->current (whose kept successors, all empty,
 * are freed first: the next one was too small; a larger one further down
 * the chain is freed too -- wasteful only, never unsafe, and only an
 * oversized `@align` or a huge struct reaches here with chunks kept). NULL
 * on OOM. */
static velo_lang_struct_chunk_t *
chunk_grow(velo_lang_struct_pool_t *pool, size_t hdr, size_t size, size_t align)
{
    velo_lang_struct_chunk_t *cur = pool->current;
    velo_lang_struct_chunk_t *dead = cur != NULL ? cur->next : pool->first;
    while (dead != NULL) {
        velo_lang_struct_chunk_t *nx = dead->next;
        pool->cap -= dead->size;
        chunk_free(dead);
        dead = nx;
    }
    size_t want = cur != NULL ? cur->size * 2 : STRUCT_CHUNK_MIN;
    if (want > STRUCT_CHUNK_MAX) {
        want = STRUCT_CHUNK_MAX;
    }
    size_t need = hdr + size + align + STRUCT_REDZONE;
    if (want < need) {
        want = need;
    }
    velo_memory_budget_t *budget = velo_task_memory_budget_running();
    velo_lang_struct_chunk_t *c = NULL;
    if (velo_memory_budget_charge(budget, (int64_t)want)) {
        c = malloc(sizeof(*c) + want);
        if (c == NULL) {
            velo_memory_budget_credit(budget, (int64_t)want);
        }
    }
    if (c == NULL) {
        if (cur != NULL) {
            cur->next = NULL;
        } else {
            pool->first = NULL;
        }
        return NULL;
    }
    c->budget = velo_memory_budget_retain(budget);
    c->next = NULL;
    c->prev = cur;
    c->base = cur != NULL ? cur->base + cur->size : 0;
    c->size = want;
    c->used = 0;
    VELO_ARENA_POISON(chunk_bytes(c), want); /* unpoisoned as handed out */
    if (cur != NULL) {
        cur->next = c;
    } else {
        pool->first = c;
    }
    pool->cap += want;
    return c;
}

/* Hand out the @p bytes at @p s, which chunk_fit placed in @p c ending at
 * offset @p end. */
static void
chunk_take(velo_lang_struct_chunk_t *c, void *s, size_t bytes, size_t end)
{
    VELO_ARENA_UNPOISON(s, bytes); /* a rewind may have poisoned it */
    /* Zero is every field's None / zero value (an inline cell's zero pair is
     * None); a rewound body is reused, so the zero is written, not assumed. */
    memset(s, 0, bytes);
    c->used = end;
}

void *
velo_lang_struct_pool_mint(velo_lang_struct_pool_t *pool, size_t hdr,
                           size_t size, size_t align)
{
    /* Bump-minted into the pool's arena (DEC-560-4 (b)): the
     * current chunk, else its kept (empty) successor, else a fresh one. */
    velo_lang_struct_chunk_t *c = pool->current;
    size_t end = 0;
    void *s = c != NULL ? chunk_fit(c, hdr, size, align, &end) : NULL;
    if (s == NULL) {
        c = c != NULL ? c->next : pool->first;
        if (c != NULL && !chunk_retag(c)) {
            return NULL;
        }
        s = c != NULL ? chunk_fit(c, hdr, size, align, &end) : NULL;
        if (s == NULL) {
            c = chunk_grow(pool, hdr, size, align);
            if (c == NULL) {
                return NULL;
            }
            s = chunk_fit(c, hdr, size, align, &end);
            assert(s != NULL && "chunk_grow sized the chunk for the object");
        }
        pool->current = c;
    }
    chunk_take(c, s, hdr + size, end);
    pool->count = c->base + end;
    return s;
}

struct velo_lang_struct *
velo_lang_struct_new(velo_lang_struct_pool_t *pool,
                     const velo_lang_struct_layout_t *layout)
{
    assert(layout != NULL && "a struct mint without its layout stamp");
    struct velo_lang_struct *s = velo_lang_struct_pool_mint(
        pool, sizeof(struct velo_lang_struct), layout->size, layout->align);
    if (s == NULL) {
        return NULL;
    }
    s->layout = layout;
    s->owner = pool; /* ownership/lifetime domain (CoW across a boundary) */
    return s;
}

struct velo_lang_struct *
velo_lang_struct_new_lent(velo_lang_struct_pool_t *pool,
                          const velo_lang_struct_layout_t *layout)
{
    assert(layout != NULL && "a struct mint without its layout stamp");
    const size_t hdr = sizeof(struct velo_lang_struct);
    velo_lang_struct_chunk_t *b = pool->behind;
    size_t end = 0;
    struct velo_lang_struct *s =
        b != NULL ? chunk_fit(b, hdr, layout->size, layout->align, &end) : NULL;
    if (s == NULL) {
        return velo_lang_struct_new(pool, layout);
    }
    chunk_take(b, s, hdr + layout->size, end);
    s->layout = layout;
    s->owner = pool; /* the per-call pool, as if it had minted it */
    return s;
}

void
velo_lang_struct_pool_rewind(velo_lang_struct_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_STRUCT, pool->count, pool->cap);
    if (mark >= pool->count) {
        return;
    }
    /* Walk back from the bump's chunk to the one the mark lies in (a scope's
     * mark is nearly always in the current chunk), emptying every chunk
     * past it; the chunks are kept. A mark at a chunk's very end (its
     * successor's base) stays in that chunk. */
    velo_lang_struct_chunk_t *c = pool->current;
    while (c != NULL && c->base >= mark && c->prev != NULL) {
        VELO_ARENA_POISON(chunk_bytes(c), c->used);
        c->used = 0;
        c = c->prev;
    }
    if (c != NULL) {
        size_t keep = mark > c->base ? mark - c->base : 0;
        if (keep < c->used) {
            VELO_ARENA_POISON(chunk_bytes(c) + keep, c->used - keep);
            c->used = keep;
        }
    }
    /* The chunk behind stays when the mark lies past it (every mark in it
     * or before it predates it); a rewind to a mark in it or before it
     * makes it current or a spare, so it is forgotten. */
    if (pool->behind != NULL &&
        mark <= pool->behind->base + pool->behind->size) {
        pool->behind = NULL;
    }
    pool->current = c;
    pool->count = mark;
}

/* Give the chunks of chain @p c consecutive positions from @p base; returns
 * the bytes they reserve. */
static size_t
chunk_rebase(velo_lang_struct_chunk_t *c, size_t base)
{
    size_t bytes = 0;
    for (; c != NULL; c = c->next) {
        c->base = base + bytes;
        bytes += c->size;
    }
    return bytes;
}

void
velo_lang_struct_pool_adopt(velo_lang_struct_pool_t *into,
                            velo_lang_struct_pool_t *from)
{
    if (into == NULL || from == NULL || from->current == NULL ||
        from->count == 0) {
        return;
    }
    velo_lang_struct_chunk_t *ufirst = from->first;
    velo_lang_struct_chunk_t *ulast = from->current;
    velo_lang_struct_chunk_t *fspare = ulast->next;
    velo_lang_struct_chunk_t *cur = into->current;
    velo_lang_struct_chunk_t *ispare = cur != NULL ? cur->next : into->first;
    /* @p into: its chain up to the bump, then @p from's minted chunks, then
     * @p from's kept ones. */
    ufirst->prev = cur;
    if (cur != NULL) {
        cur->next = ufirst;
    } else {
        into->first = ufirst;
    }
    if (fspare != NULL) {
        fspare->prev = ulast;
    }
    /* @p into's current chunk's room, which @p from's chunks now follow,
     * stays for later per-call pools (the larger of it and the old one). */
    if (cur != NULL && cur->used < cur->size &&
        (into->behind == NULL ||
         cur->size - cur->used > into->behind->size - into->behind->used)) {
        into->behind = cur;
    }
    size_t at = cur != NULL ? cur->base + cur->size : 0;
    size_t moved = chunk_rebase(ufirst, at); /* minted and kept alike */
    size_t ispare_bytes = chunk_rebase(ispare, 0);
    into->current = ulast;
    into->count = ulast->base + ulast->used;
    into->cap = into->cap - ispare_bytes + moved;
    /* @p from: @p into's kept chunks, empty */
    if (ispare != NULL) {
        ispare->prev = NULL;
    }
    from->first = ispare;
    from->current = NULL;
    from->count = 0;
    from->cap = ispare_bytes;
}

void
velo_lang_struct_pool_free(velo_lang_struct_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_STRUCT, pool->count, pool->cap);
    velo_lang_struct_chunk_t *c = pool->first;
    while (c != NULL) {
        velo_lang_struct_chunk_t *nx = c->next;
        chunk_free(c);
        c = nx;
    }
    pool->first = NULL;
    pool->current = NULL;
    pool->count = 0;
    pool->cap = 0;
    pool->behind = NULL;
}
