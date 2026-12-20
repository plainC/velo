/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/exportvalue.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/astvalue.h" /* the velo_astexport_* wrappers (astvalue.h) */
#include "velo/lang/list.h"
#include "velo/lang/slot.h" /* the slot kinds (ev_slot_t: read by static kind) */
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/type.h" /* velo_lang_type_kind_t (an element stamp) */

/* ---- the refusal channel ------------------------------------------------ */

/* SET-ONCE, like astvalue.c's reify_err: the first (deepest) refusal names
 * the field that was wrong; a caller unwinding past it must not overwrite
 * that with a vaguer message. */
static void
ev_fail(velo_exportvalue_ctx_t *ctx, const char *where, const char *what)
{
    if (ctx->err[0] != '\0') {
        return;
    }
    snprintf(ctx->err, sizeof ctx->err, "%s: %s", where, what);
}

/* `<shape>.<field>` into @p buf — the path a refusal names. */
static const char *
ev_where(char *buf, size_t cap, const velo_export_shape_t *shape,
         const velo_export_field_t *f)
{
    snprintf(buf, cap, "%s.%s", shape->velo_name, f->name);
    return buf;
}

/* ---- the identity map ---------------------------------------------------
 *
 * Open addressing, linear probing, at most half full, keyed on the SOURCE
 * node's address (a VM struct going out, a mirror struct coming in) — the
 * compiler-side twin of the generated converters' velo_cgptrmap (cgobj.h),
 * which this file cannot include: that header's latches are
 * `static VELO_THREAD_LOCAL` slots meant for the generated unit alone.
 * ---------------------------------------------------------------------- */

static size_t
ev_hash(const void *key, size_t cap)
{
    uint64_t h = (uint64_t)(uintptr_t)key * UINT64_C(0x9E3779B97F4A7C15);
    h ^= h >> 29;
    return (size_t)(h & (cap - 1));
}

static void *
ev_map_find(const velo_exportvalue_ctx_t *ctx, const void *key)
{
    if (ctx->seen_cap == 0) {
        return NULL;
    }
    for (size_t i = ev_hash(key, ctx->seen_cap);;
         i = (i + 1) & (ctx->seen_cap - 1)) {
        if (ctx->seen[i].key == NULL) {
            return NULL;
        }
        if (ctx->seen[i].key == key) {
            return ctx->seen[i].val;
        }
    }
}

static void
ev_map_place(velo_exportvalue_entry_t *slots, size_t cap, const void *key,
             void *val)
{
    size_t i = ev_hash(key, cap);
    while (slots[i].key != NULL) {
        i = (i + 1) & (cap - 1);
    }
    slots[i].key = key;
    slots[i].val = val;
}

/* False only on allocation failure. @p key is never NULL here (None is
 * decided before a node is ever mapped). */
static bool
ev_map_set(velo_exportvalue_ctx_t *ctx, const void *key, void *val)
{
    if ((ctx->seen_count + 1) * 2 > ctx->seen_cap) {
        size_t cap = ctx->seen_cap == 0 ? 64 : ctx->seen_cap * 2;
        velo_exportvalue_entry_t *grown = calloc(cap, sizeof *grown);
        if (grown == NULL) {
            return false;
        }
        for (size_t i = 0; i < ctx->seen_cap; i++) {
            if (ctx->seen[i].key != NULL) {
                ev_map_place(grown, cap, ctx->seen[i].key, ctx->seen[i].val);
            }
        }
        free(ctx->seen);
        ctx->seen = grown;
        ctx->seen_cap = cap;
    }
    ev_map_place(ctx->seen, ctx->seen_cap, key, val);
    ctx->seen_count++;
    return true;
}

/* A new top-level crossing: an empty map, zero depth, no refusal. */
static void
ev_begin(velo_exportvalue_ctx_t *ctx)
{
    if (ctx->seen_cap != 0) {
        memset(ctx->seen, 0, ctx->seen_cap * sizeof *ctx->seen);
    }
    ctx->seen_count = 0;
    ctx->depth = 0;
    ctx->err[0] = '\0';
}

/* ---- shape -> declaration ------------------------------------------------ */

/* The part of a `velo_name` after its last dot: the bare struct name every
 * candidate declaration is compared against. */
static const char *
ev_bare_name(const char *velo_name)
{
    const char *dot = strrchr(velo_name, '.');
    return dot != NULL ? dot + 1 : velo_name;
}

/* The STRUCT_DECL @p shape names among the ctx's candidates, resolved once
 * and cached; NULL (with ctx->err set) for no match or an ambiguous one. */
static const velo_ast_node_t *
ev_resolve(velo_exportvalue_ctx_t *ctx, const velo_export_shape_t *shape)
{
    for (size_t i = 0; i < ctx->nbound; i++) {
        if (ctx->bound[i].shape == shape) {
            return ctx->bound[i].decl;
        }
    }
    const char *name = ev_bare_name(shape->velo_name);
    size_t len = strlen(name);
    const velo_ast_node_t *found = NULL;
    size_t hits = 0;
    for (size_t i = 0; i < ctx->ndecls; i++) {
        const velo_ast_node_t *d = ctx->decls[i];
        if (d != NULL && d->kind == VELO_AST_STRUCT_DECL && d->text != NULL &&
            d->text_len == len && memcmp(d->text, name, len) == 0) {
            found = d;
            hits++;
        }
    }
    if (hits != 1) {
        char msg[VELO_LANG_EVAL_ERROR_MAX];
        if (hits == 0) {
            snprintf(msg, sizeof msg,
                     "no struct declaration named '%s' among the bridge's "
                     "%zu candidates",
                     name, ctx->ndecls);
        } else {
            snprintf(msg, sizeof msg,
                     "%zu struct declarations named '%s' among the bridge's "
                     "candidates (ambiguous)",
                     hits, name);
        }
        ev_fail(ctx, shape->velo_name, msg);
        return NULL;
    }
    /* THE SHAPE MUST DESCRIBE THIS DECLARATION, row for row (review
     * finding, B1): a library compiled before a field was added to the
     * declaration — the §5 case S6's freshness gate does not yet close —
     * would otherwise mint a VM struct with too few slots, which astvalue's
     * positional reads overflow. Field count AND every row's name against
     * the declaration's, once, here, at the one place a shape is cached. */
    if (shape->nfields != found->items.count) {
        char msg[VELO_LANG_EVAL_ERROR_MAX];
        snprintf(msg, sizeof msg,
                 "the shape has %u fields, the declaration %zu: the library "
                 "was compiled against a different '%s'",
                 shape->nfields, found->items.count, name);
        ev_fail(ctx, shape->velo_name, msg);
        return NULL;
    }
    for (uint32_t i = 0; i < shape->nfields; i++) {
        const velo_ast_node_t *df = found->items.items[i];
        const char *fname = shape->fields[i].name;
        if (fname == NULL || df->text == NULL ||
            strlen(fname) != df->text_len ||
            memcmp(fname, df->text, df->text_len) != 0) {
            char msg[VELO_LANG_EVAL_ERROR_MAX];
            snprintf(msg, sizeof msg,
                     "field %u is '%s' in the shape but '%.*s' in the "
                     "declaration: the library was compiled against a "
                     "different '%s'",
                     i, fname != NULL ? fname : "(null)",
                     df->text != NULL ? (int)df->text_len : 0,
                     df->text != NULL ? df->text : "", name);
            ev_fail(ctx, shape->velo_name, msg);
            return NULL;
        }
    }
    if (ctx->nbound == ctx->bound_cap) {
        size_t cap = ctx->bound_cap == 0 ? 16 : ctx->bound_cap * 2;
        velo_exportvalue_bind_t *grown =
            realloc(ctx->bound, cap * sizeof *grown);
        if (grown == NULL) {
            ev_fail(ctx, shape->velo_name, "out of memory resolving the shape");
            return NULL;
        }
        ctx->bound = grown;
        ctx->bound_cap = cap;
    }
    ctx->bound[ctx->nbound].shape = shape;
    ctx->bound[ctx->nbound].decl = found;
    ctx->nbound++;
    return found;
}

/* ---- fixed-width integer storage ----------------------------------------- */

/* A signed integer of @p size bytes at @p p — a C `bool` (1), an enum (its
 * C width, 4 on every ABI this project targets) or an int64_t (8). A width
 * this cannot read is a refusal, never a guess; the caller checks. */
static bool
ev_read_int(const void *p, uint32_t size, int64_t *out)
{
    switch (size) {
    case 1: {
        uint8_t v; /* the one 1-byte slot is a C bool: never negative */
        memcpy(&v, p, 1);
        *out = v;
        return true;
    }
    case 2: {
        int16_t v;
        memcpy(&v, p, 2);
        *out = v;
        return true;
    }
    case 4: {
        int32_t v;
        memcpy(&v, p, 4);
        *out = v;
        return true;
    }
    case 8:
        memcpy(out, p, 8);
        return true;
    default:
        return false;
    }
}

static bool
ev_write_int(void *p, uint32_t size, int64_t v)
{
    switch (size) {
    case 1: {
        int8_t w = (int8_t)v;
        memcpy(p, &w, 1);
        return true;
    }
    case 2: {
        int16_t w = (int16_t)v;
        memcpy(p, &w, 2);
        return true;
    }
    case 4: {
        int32_t w = (int32_t)v;
        memcpy(p, &w, 4);
        return true;
    }
    case 8:
        memcpy(p, &v, 8);
        return true;
    default:
        return false;
    }
}

/* ---- VM value -> mirror -------------------------------------------------- */

static bool ev_struct_to_mirror(velo_exportvalue_ctx_t *ctx,
                                const velo_export_shape_t *shape,
                                struct velo_lang_struct *s,
                                velo_export_arena_t *arena, void **out);
static bool ev_enum_ok(const velo_export_enum_t *enm, int64_t v);

/* The variant index (0-based) of the struct value @p s in @p sum, by its
 * declaration; `nvariants` (with ctx->err set) when it is none of them. */
static uint32_t
ev_variant_of(velo_exportvalue_ctx_t *ctx, const velo_export_sum_t *sum,
              const struct velo_lang_struct *s, const char *where)
{
    for (uint32_t k = 0; k < sum->nvariants; k++) {
        const velo_ast_node_t *d = ev_resolve(ctx, sum->variants[k]);
        if (d == NULL) {
            return sum->nvariants;
        }
        if (d == velo_lang_struct_decl(s)) {
            return k;
        }
    }
    const velo_ast_node_t *sd = velo_lang_struct_decl(s);
    char msg[VELO_LANG_EVAL_ERROR_MAX];
    snprintf(msg, sizeof msg, "a '%.*s' value is not a variant of sum '%s'",
             sd != NULL ? (int)sd->text_len : 9,
             sd != NULL ? sd->text : "<untagged>", sum->velo_name);
    ev_fail(ctx, where, msg);
    return sum->nvariants;
}

/* ONE VM SLOT read BY ITS STATIC KIND (docs/vm-debox-design.md
 * §R10): a struct field by its layout's kind, a list element by its list's
 * stamp. A BARE kind's value is its payload and its class (which runtime
 * object it is) is the kind's own -- a pointer kind's NULL is None -- so a
 * typed slot is never tag-read. A CELL kind's (a sum's variant, or the ANY
 * of an untyped unit-test layout / an unconstrained `[]`) class is the
 * cell's tag, real data: ev_slot_class is the one place it is read. */
typedef struct ev_slot {
    velo_lang_type_kind_t stamp; /* the slot's static kind */
    velo_lang_value_t v;         /* the payload (a cell kind's: the cell's) */
    velo_lang_cell_t c;          /* the cell, for a cell kind only */
} ev_slot_t;

static ev_slot_t
ev_field_slot(const struct velo_lang_struct *s, size_t i)
{
    ev_slot_t r = {0};
    r.stamp = velo_lang_struct_layout_of(s)->kinds[i];
    if (velo_lang_slot_is_cell(r.stamp)) {
        r.c = velo_lang_struct_get_cell(s, i);
        r.v = velo_lang_cell_payload(r.c);
    } else {
        r.v = velo_lang_struct_get(s, i);
    }
    return r;
}

static ev_slot_t
ev_elem_slot(const struct velo_lang_list *l, size_t i)
{
    ev_slot_t r = {0};
    r.stamp = velo_lang_list_slot_kind(l, i);
    if (velo_lang_slot_is_cell(r.stamp)) {
        r.c = velo_lang_list_get_cell(l, i);
        r.v = velo_lang_cell_payload(r.c);
    } else {
        r.v = velo_lang_list_get(l, i);
    }
    return r;
}

/* The runtime class of @p sl's value: a bare kind's by its kind (the NULL of
 * a pointer kind is None: velo_lang_cell_of's rule), a cell kind's by the
 * cell's tag. */
static velo_lang_value_kind_t
ev_slot_class(const ev_slot_t *sl)
{
    if (velo_lang_slot_is_cell(sl->stamp)) {
        return VELO_LANG_CELL_TAG_READ(sl->c);
    }
    velo_lang_value_kind_t cls = VELO_LANG_NONE;
    (void)velo_lang_slot_bare_tag(sl->stamp, &cls);
    bool scalar =
        cls == VELO_LANG_INT || cls == VELO_LANG_BOOL || cls == VELO_LANG_FLOAT;
    return !scalar && sl->v.as.obj == NULL ? VELO_LANG_NONE : cls;
}

/* The sum mirror of @p v (a variant struct value, or None: the NULL
 * pointer) at @p dst: the zero value for None, else the public tag and the
 * payload's mirror. @p cls is the value's class (ev_slot_class). */
static bool
ev_sum_to_mirror(velo_exportvalue_ctx_t *ctx, const velo_export_sum_t *sum,
                 velo_lang_value_kind_t cls, velo_lang_value_t v,
                 velo_export_arena_t *arena, void *dst, const char *where)
{
    memset(dst, 0, sum->size);
    if (cls == VELO_LANG_NONE) {
        return true;
    }
    if (cls != VELO_LANG_STRUCT || v.as.strct == NULL) {
        ev_fail(ctx, where, "a non-struct value where a sum was declared");
        return false;
    }
    uint32_t k = ev_variant_of(ctx, sum, v.as.strct, where);
    if (k == sum->nvariants) {
        return false;
    }
    void *payload = NULL;
    if (!ev_struct_to_mirror(ctx, sum->variants[k], v.as.strct, arena,
                             &payload)) {
        return false;
    }
    if (!ev_write_int((char *)dst + sum->tag_offset, sum->tag_size,
                      (int64_t)k + 1)) {
        ev_fail(ctx, where, "a sum tag width this converter cannot write");
        return false;
    }
    memcpy((char *)dst + sum->as_offset, (const void *)&payload,
           sizeof payload);
    return true;
}

/* ONE SLOT — a struct field or a list element — of kind @p kind and storage
 * width @p size at @p dst, from the VM slot @p sl (ev_slot_t: read by its
 * static kind). The one place the kinds are interpreted on the way out; a
 * field and an element are the same slot with a different (offset, width). */
static bool
ev_slot_to_mirror(velo_exportvalue_ctx_t *ctx, uint8_t kind, uint32_t size,
                  const velo_export_shape_t *sub, const velo_export_sum_t *sum,
                  const velo_export_enum_t *enm, const ev_slot_t *sl,
                  velo_export_arena_t *arena, void *dst, const char *where)
{
    velo_lang_value_kind_t tag = ev_slot_class(sl);
    velo_lang_value_t v = sl->v;
    switch ((velo_export_kind_t)kind) {
    case VELO_EXPORT_KIND_INT:
    case VELO_EXPORT_KIND_ENUM:
    case VELO_EXPORT_KIND_BOOL: {
        /* STRICT kinds (review finding, N2): a VM bool where an int / enum
         * was declared, or an int where a bool was, is the drift class — a
         * checked program never produces it, so it is refused, not
         * normalised. */
        int64_t i;
        if (kind == VELO_EXPORT_KIND_BOOL) {
            if (tag != VELO_LANG_BOOL) {
                ev_fail(ctx, where,
                        "a non-bool value where a bool was declared");
                return false;
            }
            i = v.as.b ? 1 : 0;
        } else {
            if (tag != VELO_LANG_INT) {
                ev_fail(ctx, where,
                        "a non-int value where an int / enum was declared");
                return false;
            }
            i = v.as.i;
        }
        if (kind == VELO_EXPORT_KIND_ENUM && !ev_enum_ok(enm, i)) {
            char msg[VELO_LANG_EVAL_ERROR_MAX];
            snprintf(msg, sizeof msg,
                     "enum ordinal %lld is not a member of '%s'", (long long)i,
                     enm != NULL ? enm->velo_name : "(no enum table)");
            ev_fail(ctx, where, msg);
            return false;
        }
        if (!ev_write_int(dst, size, i)) {
            ev_fail(ctx, where, "an integer width this converter cannot write");
            return false;
        }
        return true;
    }
    case VELO_EXPORT_KIND_FLOAT:
        if (tag != VELO_LANG_FLOAT || size != sizeof(double)) {
            ev_fail(ctx, where, "a non-float value where a float was declared");
            return false;
        }
        memcpy(dst, &v.as.f, sizeof(double));
        return true;
    case VELO_EXPORT_KIND_STR: {
        velo_export_str_t *s = (velo_export_str_t *)dst;
        if (size != sizeof *s) {
            ev_fail(ctx, where, "a string slot of the wrong width");
            return false;
        }
        if (tag == VELO_LANG_NONE) {
            *s = velo_export_str_empty(); /* a None str crosses as {"", 0} */
            return true;
        }
        if (tag != VELO_LANG_STRING || v.as.str == NULL) {
            ev_fail(ctx, where, "a non-string value where a str was declared");
            return false;
        }
        if (!velo_export_str_copy(arena, velo_lang_str_bytes(v.as.str),
                                  (int64_t)velo_lang_str_len(v.as.str), s)) {
            ev_fail(ctx, where, "out of memory copying a string");
            return false;
        }
        return true;
    }
    case VELO_EXPORT_KIND_STRUCT: {
        void *p = NULL;
        if (size != sizeof p) {
            ev_fail(ctx, where, "a struct slot that is not pointer-wide");
            return false;
        }
        if (tag != VELO_LANG_NONE) {
            if (tag != VELO_LANG_STRUCT || v.as.strct == NULL || sub == NULL) {
                ev_fail(ctx, where,
                        "a non-struct value where a struct was declared");
                return false;
            }
            if (!ev_struct_to_mirror(ctx, sub, v.as.strct, arena, &p)) {
                return false;
            }
        }
        memcpy(dst, (const void *)&p, sizeof p);
        return true;
    }
    case VELO_EXPORT_KIND_SUM:
        if (sum == NULL || size != sum->size) {
            ev_fail(ctx, where, "a sum slot with no table or the wrong width");
            return false;
        }
        return ev_sum_to_mirror(ctx, sum, tag, v, arena, dst, where);
    case VELO_EXPORT_KIND_LIST:
    default:
        ev_fail(ctx, where, "a kind this converter cannot write");
        return false;
    }
}

/* A LIST field @p f of @p shape (its mirror at @p dst, read as a
 * velo_export_list_view_t) from the VM slot @p sl: `len` elements copied
 * iteratively into one arena array — a list's length adds no frame. */
static bool
ev_list_to_mirror(velo_exportvalue_ctx_t *ctx, const velo_export_shape_t *shape,
                  const velo_export_field_t *f, const ev_slot_t *sl,
                  velo_export_arena_t *arena, void *dst, const char *where)
{
    velo_export_list_view_t *view = (velo_export_list_view_t *)dst;
    view->items = NULL;
    view->len = 0;
    velo_lang_value_kind_t tag = ev_slot_class(sl);
    if (tag == VELO_LANG_NONE) {
        return true; /* no list value at all: the empty list */
    }
    if (tag != VELO_LANG_LIST || sl->v.as.list == NULL) {
        ev_fail(ctx, where, "a non-list value where a List was declared");
        return false;
    }
    const struct velo_lang_list *l = sl->v.as.list;
    size_t n = velo_lang_list_len(l);
    if (n == 0) {
        return true;
    }
    if (f->elem_size == 0 || n > SIZE_MAX / f->elem_size) {
        ev_fail(ctx, where, "a list too long to mirror");
        return false;
    }
    char *items = velo_arena_alloc(&arena->velo__arena, n * f->elem_size);
    if (items == NULL) {
        ev_fail(ctx, where, "out of memory copying a list");
        return false;
    }
    memset(items, 0, n * f->elem_size);
    char ewhere[VELO_LANG_EVAL_ERROR_MAX];
    snprintf(ewhere, sizeof ewhere, "%s.%s[]", shape->velo_name, f->name);
    for (size_t i = 0; i < n; i++) {
        ev_slot_t el = ev_elem_slot(l, i);
        if (!ev_slot_to_mirror(ctx, f->elem_kind, f->elem_size, f->sub, f->sum,
                               f->enm, &el, arena, items + i * f->elem_size,
                               ewhere)) {
            return false;
        }
    }
    view->items = items;
    view->len = (int64_t)n;
    return true;
}

static bool
ev_struct_to_mirror(velo_exportvalue_ctx_t *ctx,
                    const velo_export_shape_t *shape,
                    struct velo_lang_struct *s, velo_export_arena_t *arena,
                    void **out)
{
    *out = NULL;
    void *hit = ev_map_find(ctx, s);
    if (hit != NULL) {
        *out = hit; /* reached twice: one mirror node, and a cycle ends here */
        return true;
    }
    const velo_ast_node_t *decl = ev_resolve(ctx, shape);
    if (decl == NULL) {
        return false;
    }
    const velo_ast_node_t *sd = velo_lang_struct_decl(s);
    if (sd != decl) {
        char msg[VELO_LANG_EVAL_ERROR_MAX];
        snprintf(msg, sizeof msg, "a '%.*s' value where the shape expects it",
                 sd != NULL ? (int)sd->text_len : 9,
                 sd != NULL ? sd->text : "<untagged>");
        ev_fail(ctx, shape->velo_name, msg);
        return false;
    }
    if (velo_lang_struct_nfields(s) != shape->nfields) {
        ev_fail(ctx, shape->velo_name,
                "the value's field count differs from the shape's");
        return false;
    }
    if (ctx->depth >= VELO_EXPORTVALUE_MAX_DEPTH) {
        ev_fail(ctx, shape->velo_name, "nested too deeply to mirror");
        return false;
    }
    size_t size = shape->size != 0 ? shape->size : 1;
    /* At the mirror's own alignment (review finding, S4): a `@align[N]`
     * struct's mirror carries VELO_EXPORT_ALIGNAS(N), and velo_arena_alloc
     * guarantees only VELO_ARENA_ALIGN. */
    void *m = velo_arena_alloc_aligned(&arena->velo__arena, size,
                                       shape->align != 0 ? shape->align : 1);
    if (m == NULL || !ev_map_set(ctx, s, m)) {
        ev_fail(ctx, shape->velo_name, "out of memory copying a struct");
        return false;
    }
    memset(m, 0, size);
    ctx->depth++;
    bool ok = true;
    char where[VELO_LANG_EVAL_ERROR_MAX];
    for (uint32_t i = 0; i < shape->nfields && ok; i++) {
        const velo_export_field_t *f = &shape->fields[i];
        void *dst = (char *)m + f->offset;
        ev_where(where, sizeof where, shape, f);
        /* The field by its layout's static kind: a
         * typed field is never tag-read on the way out. */
        ev_slot_t fs = ev_field_slot(s, i);
        if (f->kind == VELO_EXPORT_KIND_LIST) {
            ok = ev_list_to_mirror(ctx, shape, f, &fs, arena, dst, where);
        } else {
            ok = ev_slot_to_mirror(ctx, f->kind, f->size, f->sub, f->sum,
                                   f->enm, &fs, arena, dst, where);
        }
    }
    ctx->depth--;
    *out = ok ? m : NULL;
    return ok;
}

bool
velo_exportvalue_to_mirror(velo_exportvalue_ctx_t *ctx,
                           const velo_export_shape_t *shape,
                           velo_lang_cell_t value, velo_export_arena_t *arena,
                           void **out)
{
    *out = NULL;
    ev_begin(ctx);
    if (shape == NULL || arena == NULL) {
        ev_fail(ctx, "to_mirror", "no shape or no arena");
        return false;
    }
    /* @p value is a STRUCT-kinded view (exportvalue.h's precondition; every
     * caller passes reflect's STRUCT-widened cell): its payload is the
     * struct pointer, NULL for None -- read by that kind, never its tag. */
    struct velo_lang_struct *sv = velo_lang_cell_payload(value).as.strct;
    if (sv == NULL) {
        return true;
    }
    return ev_struct_to_mirror(ctx, shape, sv, arena, out);
}

bool
velo_exportvalue_to_mirror_sum(velo_exportvalue_ctx_t *ctx,
                               const velo_export_sum_t *sum,
                               velo_lang_cell_t value,
                               velo_export_arena_t *arena, void *out)
{
    ev_begin(ctx);
    if (sum == NULL || arena == NULL || out == NULL) {
        ev_fail(ctx, "to_mirror_sum", "no sum table, no arena or no output");
        return false;
    }
    /* @p value is a SUM cell (exportvalue.h): every variant is a struct, so
     * the payload is the test -- NULL is None (DEC-LG-7). */
    velo_lang_value_t pv = velo_lang_cell_payload(value);
    return ev_sum_to_mirror(
        ctx, sum, pv.as.strct == NULL ? VELO_LANG_NONE : VELO_LANG_STRUCT, pv,
        arena, out, sum->velo_name);
}

/* Is @p v an ordinal enum table @p enm admits — one of its members' values,
 * or for a `@flags` enum any subset of their bits? The twin of the unit's
 * generated `enum_ok` validator (emit_export_enum_validator). A row with
 * no table (a drift between emitter and reader) admits nothing. */
static bool
ev_enum_ok(const velo_export_enum_t *enm, int64_t v)
{
    if (enm == NULL) {
        return false;
    }
    if (enm->flags) {
        int64_t bits = 0;
        for (uint32_t i = 0; i < enm->nmembers; i++) {
            bits |= enm->values[i];
        }
        return (v & ~bits) == 0;
    }
    for (uint32_t i = 0; i < enm->nmembers; i++) {
        if (enm->values[i] == v) {
            return true;
        }
    }
    return false;
}

/* ---- mirror -> VM value -------------------------------------------------- */

static bool ev_struct_from_mirror(velo_exportvalue_ctx_t *ctx,
                                  const velo_export_shape_t *shape,
                                  const void *src, velo_lang_cell_t *out);

static bool
ev_sum_from_mirror(velo_exportvalue_ctx_t *ctx, const velo_export_sum_t *sum,
                   const void *src, velo_lang_cell_t *out, const char *where)
{
    *out = velo_lang_cell_none();
    int64_t tag;
    if (!ev_read_int((const char *)src + sum->tag_offset, sum->tag_size,
                     &tag)) {
        ev_fail(ctx, where, "a sum tag width this converter cannot read");
        return false;
    }
    if (tag < 0 || (uint64_t)tag > sum->nvariants) {
        /* An unknown tag is a refusal WHATEVER the payload (review finding,
         * S2): the generated in-converter's `default:` arm faults before it
         * looks at `as.*`, and so does this. */
        char msg[VELO_LANG_EVAL_ERROR_MAX];
        snprintf(msg, sizeof msg, "tag %lld is outside sum '%s' (0..%u)",
                 (long long)tag, sum->velo_name, sum->nvariants);
        ev_fail(ctx, where, msg);
        return false;
    }
    void *payload;
    memcpy((void *)&payload, (const char *)src + sum->as_offset,
           sizeof payload);
    if (tag == 0 || payload == NULL) {
        return true; /* None under a NONE tag, and under a KNOWN tag with no
                      * payload (DEC-LG-7: the payload is the test) */
    }
    return ev_struct_from_mirror(ctx, sum->variants[tag - 1], payload, out);
}

/* The element stamp of a VM list minted from a mirror list
 * whose element is the velo_export_kind_t @p kind, into @p *out: the static
 * kind the element converts to (ev_slot_from_mirror's arms). A str slot is a
 * str or a bytes -- both the STRING runtime object, and the stamps admit the
 * same values. A LIST is never an element (cgexport.h): false for it and for
 * any kind this converter cannot read, which the caller refuses -- never an
 * ANY stamp guessed for it. */
static bool
ev_elem_stamp(uint8_t kind, velo_lang_type_kind_t *out)
{
    switch ((velo_export_kind_t)kind) {
    case VELO_EXPORT_KIND_INT:
        *out = VELO_LT_INT;
        return true;
    case VELO_EXPORT_KIND_FLOAT:
        *out = VELO_LT_FLOAT;
        return true;
    case VELO_EXPORT_KIND_BOOL:
        *out = VELO_LT_BOOL;
        return true;
    case VELO_EXPORT_KIND_ENUM:
        *out = VELO_LT_ENUM;
        return true;
    case VELO_EXPORT_KIND_STR:
        *out = VELO_LT_STRING;
        return true;
    case VELO_EXPORT_KIND_STRUCT:
        *out = VELO_LT_STRUCT;
        return true;
    case VELO_EXPORT_KIND_SUM:
        *out = VELO_LT_SUM;
        return true;
    default:
        return false;
    }
}

/* ONE SLOT on the way in — the twin of ev_slot_to_mirror. */
static bool
ev_slot_from_mirror(velo_exportvalue_ctx_t *ctx, uint8_t kind, uint32_t size,
                    const velo_export_shape_t *sub,
                    const velo_export_sum_t *sum, const velo_export_enum_t *enm,
                    const void *src, velo_lang_cell_t *out, const char *where)
{
    *out = velo_lang_cell_none();
    switch ((velo_export_kind_t)kind) {
    case VELO_EXPORT_KIND_INT:
    case VELO_EXPORT_KIND_ENUM:
    case VELO_EXPORT_KIND_BOOL: {
        int64_t i;
        if (!ev_read_int(src, size, &i)) {
            ev_fail(ctx, where, "an integer width this converter cannot read");
            return false;
        }
        if (kind == VELO_EXPORT_KIND_ENUM && !ev_enum_ok(enm, i)) {
            /* The ordinal the declaration does not have (review finding,
             * S1): the generated in-converter faults on it through
             * its `enum_ok` validator, and astvalue's ordinal-to-token maps
             * would otherwise silently read it as member 0. */
            char msg[VELO_LANG_EVAL_ERROR_MAX];
            snprintf(msg, sizeof msg,
                     "enum ordinal %lld is not a member of '%s'", (long long)i,
                     enm != NULL ? enm->velo_name : "(no enum table)");
            ev_fail(ctx, where, msg);
            return false;
        }
        *out = kind == VELO_EXPORT_KIND_BOOL
                   ? velo_lang_cell_make(VELO_LANG_BOOL, velo_lang_bool(i != 0))
                   : velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(i));
        return true;
    }
    case VELO_EXPORT_KIND_FLOAT: {
        double d;
        if (size != sizeof d) {
            ev_fail(ctx, where, "a float slot of the wrong width");
            return false;
        }
        memcpy(&d, src, sizeof d);
        *out = velo_lang_cell_make(VELO_LANG_FLOAT, velo_lang_float(d));
        return true;
    }
    case VELO_EXPORT_KIND_STR: {
        const velo_export_str_t *s = (const velo_export_str_t *)src;
        if (size != sizeof *s) {
            ev_fail(ctx, where, "a string slot of the wrong width");
            return false;
        }
        if (s->len < 0 || (s->bytes == NULL && s->len > 0)) {
            ev_fail(ctx, where,
                    "a malformed string (len < 0, or NULL bytes with len > 0)");
            return false;
        }
        struct velo_lang_string *str =
            velo_lang_string_new(ctx->strpool, s->bytes, (size_t)s->len);
        if (str == NULL) {
            ev_fail(ctx, where, "out of memory copying a string");
            return false;
        }
        *out =
            velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(str));
        return true;
    }
    case VELO_EXPORT_KIND_STRUCT: {
        const void *p;
        if (size != sizeof p || sub == NULL) {
            ev_fail(ctx, where, "a struct slot that is not pointer-wide");
            return false;
        }
        memcpy((void *)&p, src, sizeof p);
        if (p == NULL) {
            return true; /* None */
        }
        return ev_struct_from_mirror(ctx, sub, p, out);
    }
    case VELO_EXPORT_KIND_SUM:
        if (sum == NULL || size != sum->size) {
            ev_fail(ctx, where, "a sum slot with no table or the wrong width");
            return false;
        }
        return ev_sum_from_mirror(ctx, sum, src, out, where);
    case VELO_EXPORT_KIND_LIST:
    default:
        ev_fail(ctx, where, "a kind this converter cannot read");
        return false;
    }
}

static bool
ev_list_from_mirror(velo_exportvalue_ctx_t *ctx,
                    const velo_export_shape_t *shape,
                    const velo_export_field_t *f, const void *src,
                    velo_lang_cell_t *out, const char *where)
{
    *out = velo_lang_cell_none();
    const velo_export_list_view_t *view = (const velo_export_list_view_t *)src;
    if (view->len < 0 || (view->items == NULL && view->len > 0)) {
        ev_fail(ctx, where,
                "a malformed list (len < 0, or NULL items with len > 0)");
        return false;
    }
    if (ctx->lpool == NULL) {
        ev_fail(ctx, where, "no list pool to mint into");
        return false;
    }
    size_t n = (size_t)view->len;
    char ewhere[VELO_LANG_EVAL_ERROR_MAX];
    snprintf(ewhere, sizeof ewhere, "%s.%s[]", shape->velo_name, f->name);
    velo_lang_type_kind_t stamp;
    if (!ev_elem_stamp(f->elem_kind, &stamp)) {
        ev_fail(ctx, ewhere, "a kind this converter cannot read");
        return false;
    }
    struct velo_lang_list *list = velo_lang_list_new(ctx->lpool, n, stamp);
    if (list == NULL) {
        ev_fail(ctx, where, "out of memory minting a list");
        return false;
    }
    *out = velo_lang_cell_make(VELO_LANG_LIST, velo_lang_list_value(list));
    for (size_t i = 0; i < n; i++) {
        velo_lang_cell_t elem;
        if (!ev_slot_from_mirror(
                ctx, f->elem_kind, f->elem_size, f->sub, f->sum, f->enm,
                (const char *)view->items + i * f->elem_size, &elem, ewhere)) {
            return false;
        }
        velo_lang_list_set_cell(list, i, elem);
    }
    return true;
}

static bool
ev_struct_from_mirror(velo_exportvalue_ctx_t *ctx,
                      const velo_export_shape_t *shape, const void *src,
                      velo_lang_cell_t *out)
{
    *out = velo_lang_cell_none();
    void *hit = ev_map_find(ctx, src);
    if (hit != NULL) {
        *out = velo_lang_cell_make(
            VELO_LANG_STRUCT,
            velo_lang_struct_value((struct velo_lang_struct *)hit));
        return true;
    }
    const velo_ast_node_t *decl = ev_resolve(ctx, shape);
    if (decl == NULL) {
        return false;
    }
    if (ctx->depth >= VELO_EXPORTVALUE_MAX_DEPTH) {
        ev_fail(ctx, shape->velo_name, "nested too deeply to read");
        return false;
    }
    if (ctx->spool == NULL || ctx->strpool == NULL) {
        ev_fail(ctx, shape->velo_name, "no struct / string pool to mint into");
        return false;
    }
    /* The decl's layout: interned by whoever owns the decls
     * (the program eagerly, the macro layer's decls at collect time). */
    const velo_lang_struct_layout_t *layout =
        ctx->layouts != NULL ? velo_lang_struct_layouts_find(ctx->layouts, decl)
                             : NULL;
    if (layout == NULL) {
        ev_fail(ctx, shape->velo_name, "no struct layout to mint from");
        return false;
    }
    if (layout->nfields != shape->nfields) {
        ev_fail(ctx, shape->velo_name,
                "the mirror's field count differs from the declaration's");
        return false;
    }
    struct velo_lang_struct *s = velo_lang_struct_new(ctx->spool, layout);
    if (s == NULL || !ev_map_set(ctx, src, s)) {
        ev_fail(ctx, shape->velo_name, "out of memory minting a struct");
        return false;
    }
    *out = velo_lang_cell_make(VELO_LANG_STRUCT, velo_lang_struct_value(s));
    ctx->depth++;
    bool ok = true;
    char where[VELO_LANG_EVAL_ERROR_MAX];
    for (uint32_t i = 0; i < shape->nfields && ok; i++) {
        const velo_export_field_t *f = &shape->fields[i];
        const void *fsrc = (const char *)src + f->offset;
        ev_where(where, sizeof where, shape, f);
        velo_lang_cell_t fv = velo_lang_cell_none();
        if (f->kind == VELO_EXPORT_KIND_LIST) {
            ok = ev_list_from_mirror(ctx, shape, f, fsrc, &fv, where);
        } else {
            ok = ev_slot_from_mirror(ctx, f->kind, f->size, f->sub, f->sum,
                                     f->enm, fsrc, &fv, where);
        }
        if (ok) {
            velo_lang_struct_set_cell(s, i, fv);
        }
    }
    ctx->depth--;
    if (!ok) {
        *out = velo_lang_cell_none();
    }
    return ok;
}

bool
velo_exportvalue_from_mirror(velo_exportvalue_ctx_t *ctx,
                             const velo_export_shape_t *shape,
                             const void *mirror, velo_lang_cell_t *out)
{
    *out = velo_lang_cell_none();
    ev_begin(ctx);
    if (shape == NULL) {
        ev_fail(ctx, "from_mirror", "no shape");
        return false;
    }
    if (mirror == NULL) {
        return true;
    }
    return ev_struct_from_mirror(ctx, shape, mirror, out);
}

bool
velo_exportvalue_from_mirror_sum(velo_exportvalue_ctx_t *ctx,
                                 const velo_export_sum_t *sum,
                                 const void *mirror, velo_lang_cell_t *out)
{
    *out = velo_lang_cell_none();
    ev_begin(ctx);
    if (sum == NULL || mirror == NULL) {
        ev_fail(ctx, "from_mirror_sum", "no sum table or no mirror");
        return false;
    }
    return ev_sum_from_mirror(ctx, sum, mirror, out, sum->velo_name);
}

/* ---- the session --------------------------------------------------------- */

void
velo_exportvalue_ctx_init(velo_exportvalue_ctx_t *ctx,
                          const velo_ast_node_t *const *decls, size_t ndecls,
                          const struct velo_lang_struct_layouts *layouts,
                          struct velo_lang_struct_pool *spool,
                          struct velo_lang_list_pool *lpool,
                          struct velo_lang_string_pool *strpool)
{
    memset(ctx, 0, sizeof *ctx);
    ctx->decls = decls;
    ctx->ndecls = ndecls;
    ctx->layouts = layouts;
    ctx->spool = spool;
    ctx->lpool = lpool;
    ctx->strpool = strpool;
}

void
velo_exportvalue_ctx_fini(velo_exportvalue_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    free(ctx->bound);
    ctx->bound = NULL;
    ctx->nbound = 0;
    ctx->bound_cap = 0;
    free(ctx->seen);
    ctx->seen = NULL;
    ctx->seen_cap = 0;
    ctx->seen_count = 0;
}

/* ---- the astvalue bridge (astvalue.h's velo_astexport_* wrappers) --------
 *
 * reflect + convert, and convert + reify: astvalue.c owns both ends and is
 * untouched; the VM value in the middle is a per-call scratch (three pools
 * created here, freed before returning). A refusal of the CONVERSION is
 * reported through the astvalue ctx's own one diagnostic channel,
 * `reify_err` (set-once, so a real reify refusal is never overwritten), in
 * both directions — a reflect that converted nothing has no other place to
 * say why.
 * ---------------------------------------------------------------------- */

static void
bridge_report(velo_astvalue_ctx_t *ctx, const velo_exportvalue_ctx_t *ev)
{
    if (ctx->reify_err[0] == '\0' && ev->err[0] != '\0') {
        snprintf(ctx->reify_err, sizeof ctx->reify_err, "bridge: %s", ev->err);
    }
}

/* The shared reflect-then-convert body: @p reflect is one of astvalue.h's
 * reflect functions (expr / stmt / taskdecl share one signature); exactly
 * one of @p shape / @p sum is given and decides which converter runs. */
static bool
bridge_reflect(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
               bool (*reflect)(velo_astvalue_ctx_t *,
                               const velo_astvalue_decls_t *,
                               struct velo_lang_struct_pool *,
                               struct velo_lang_list_pool *,
                               struct velo_lang_string_pool *,
                               const velo_ast_node_t *, velo_lang_cell_t *),
               const velo_ast_node_t *node, velo_export_arena_t *arena,
               const velo_export_shape_t *shape, const velo_export_sum_t *sum,
               void *out)
{
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_lang_cell_t v;
    bool ok = reflect(ctx, decls, &spool, &lpool, &strpool, node, &v);
    if (ok) {
        velo_exportvalue_ctx_t ev;
        velo_exportvalue_ctx_init(&ev, decls->decl, VELO_ASTVAL_COUNT, NULL,
                                  NULL, NULL, NULL);
        ok = sum != NULL
                 ? velo_exportvalue_to_mirror_sum(&ev, sum, v, arena, out)
                 : velo_exportvalue_to_mirror(&ev, shape, v, arena,
                                              (void **)out);
        bridge_report(ctx, &ev);
        velo_exportvalue_ctx_fini(&ev);
    }
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    return ok;
}

bool
velo_astexport_reflect_expr(velo_astvalue_ctx_t *ctx,
                            const velo_astvalue_decls_t *decls,
                            const velo_ast_node_t *node,
                            struct velo_export_arena *arena,
                            const struct velo_export_sum *sum, void *out)
{
    return bridge_reflect(ctx, decls, velo_astvalue_reflect_expr, node, arena,
                          NULL, sum, out);
}

bool
velo_astexport_reflect_stmt(velo_astvalue_ctx_t *ctx,
                            const velo_astvalue_decls_t *decls,
                            const velo_ast_node_t *node,
                            struct velo_export_arena *arena,
                            const struct velo_export_sum *sum, void *out)
{
    return bridge_reflect(ctx, decls, velo_astvalue_reflect_stmt, node, arena,
                          NULL, sum, out);
}

bool
velo_astexport_reflect_taskdecl(velo_astvalue_ctx_t *ctx,
                                const velo_astvalue_decls_t *decls,
                                const velo_ast_node_t *node,
                                struct velo_export_arena *arena,
                                const struct velo_export_shape *shape,
                                void **out)
{
    *out = NULL;
    return bridge_reflect(ctx, decls, velo_astvalue_reflect_taskdecl, node,
                          arena, shape, NULL, (void *)out);
}

/* The shared convert-then-reify body for the two sums: @p reify is
 * velo_astvalue_reify_expr or _stmt. */
static velo_ast_node_t *
bridge_reify_sum(velo_astvalue_ctx_t *ctx, const velo_astvalue_decls_t *decls,
                 velo_ast_node_t *owner_program,
                 velo_ast_node_t *(*reify)(velo_astvalue_ctx_t *,
                                           const velo_astvalue_decls_t *,
                                           velo_ast_node_t *, velo_lang_cell_t,
                                           const velo_ast_node_t *),
                 const velo_export_sum_t *sum, const void *mirror,
                 const velo_ast_node_t *at)
{
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(&ev, decls->decl, VELO_ASTVAL_COUNT,
                              &decls->layouts, &spool, &lpool, &strpool);
    velo_lang_cell_t v;
    velo_ast_node_t *node = NULL;
    if (velo_exportvalue_from_mirror_sum(&ev, sum, mirror, &v)) {
        if (velo_lang_cell_payload(v).as.obj == NULL) {
            /* A None mirror (tag 0, or a NULL payload) names no node; reify
             * would refuse a non-struct value without saying this. */
            if (ctx->reify_err[0] == '\0') {
                snprintf(ctx->reify_err, sizeof ctx->reify_err,
                         "bridge: the %s mirror is None (tag 0 or a NULL "
                         "payload): no node to reify",
                         sum->velo_name);
            }
        } else {
            node = reify(ctx, decls, owner_program, v, at);
        }
    }
    bridge_report(ctx, &ev);
    velo_exportvalue_ctx_fini(&ev);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    return node;
}

velo_ast_node_t *
velo_astexport_reify_expr(velo_astvalue_ctx_t *ctx,
                          const velo_astvalue_decls_t *decls,
                          velo_ast_node_t *owner_program,
                          const struct velo_export_sum *sum, const void *mirror,
                          const velo_ast_node_t *at)
{
    return bridge_reify_sum(ctx, decls, owner_program, velo_astvalue_reify_expr,
                            sum, mirror, at);
}

velo_ast_node_t *
velo_astexport_reify_stmt(velo_astvalue_ctx_t *ctx,
                          const velo_astvalue_decls_t *decls,
                          velo_ast_node_t *owner_program,
                          const struct velo_export_sum *sum, const void *mirror,
                          const velo_ast_node_t *at)
{
    return bridge_reify_sum(ctx, decls, owner_program, velo_astvalue_reify_stmt,
                            sum, mirror, at);
}

velo_ast_node_t *
velo_astexport_reify_taskdecl(velo_astvalue_ctx_t *ctx,
                              const velo_astvalue_decls_t *decls,
                              velo_ast_node_t *owner_program,
                              const struct velo_export_shape *shape,
                              const void *mirror, const velo_ast_node_t *at)
{
    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(&ev, decls->decl, VELO_ASTVAL_COUNT,
                              &decls->layouts, &spool, &lpool, &strpool);
    velo_lang_cell_t v;
    velo_ast_node_t *node = NULL;
    if (velo_exportvalue_from_mirror(&ev, shape, mirror, &v) &&
        velo_lang_cell_payload(v).as.strct != NULL) {
        /* reify_decl_list is the one TaskDecl reify astvalue.h offers (a
         * macro's output is a LIST of them): a singleton list in, exactly one
         * declaration out. */
        struct velo_lang_list *one =
            velo_lang_list_new(&lpool, 0, VELO_LT_STRUCT); /* List[TaskDecl] */
        velo_ast_list_t reified = {0};
        if (one != NULL &&
            velo_lang_list_append(one, velo_lang_cell_payload(v)) &&
            velo_astvalue_reify_decl_list(ctx, decls, owner_program, one, at,
                                          &reified)) {
            if (reified.count == 1) {
                node = reified.items[0];
                reified.count = 0;
            } else if (ctx->reify_err[0] == '\0') {
                snprintf(ctx->reify_err, sizeof ctx->reify_err,
                         "bridge: reify_decl_list produced %zu declarations "
                         "from one TaskDecl mirror, expected 1",
                         reified.count);
            }
        }
        for (size_t i = 0; i < reified.count; i++) {
            velo_ast_free(reified.items[i]);
        }
        free((void *)reified.items);
    } else if (ctx->reify_err[0] == '\0' && ev.err[0] == '\0') {
        snprintf(ctx->reify_err, sizeof ctx->reify_err,
                 "bridge: the %s mirror is NULL (None): no declaration to "
                 "reify",
                 shape != NULL ? shape->velo_name : "TaskDecl");
    }
    bridge_report(ctx, &ev);
    velo_exportvalue_ctx_fini(&ev);
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    return node;
}
