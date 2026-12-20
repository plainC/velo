/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_desc.c
 * @brief VM compiler: render and equality descriptors, struct layouts.
 *
 * The per-program tables an instruction's operand indexes: print and
 * equality descriptors, native argument kinds, struct declarations and
 * layouts, method-call records and raw string literals.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/compiler_internal.h"
#include "velo/lang/meta.h"
#include "velo/lang/render.h" /* velo_lang_render_desc_t (render_desc_of) */
#include "velo/lang/slot.h" /* velo_lang_slot_kind_of_type (container stamps), _bare_tag */
#include "velo/lang/struct.h" /* the layout stamps */
#include "velo/lang/type.h"

/* The render DESCRIPTOR of @p ty (velo/lang/render.h): the
 * type's render-relevant projection, built recursively into the chunk's
 * descriptor arena (program-lifetime, like the type it projects). An enum's
 * string form is decided HERE, once, by the one predicate
 * (velo_lang_enum_str_form) -- never at render time. NULL for a NULL type
 * (a COW / channel entry; a print argument's type is always recorded)
 * and on OOM (@p *oom set). */
static const velo_lang_render_desc_t *
render_desc_of(velo_chunk_t *ch, const velo_lang_type_t *ty, bool *oom)
{
    if (ty == NULL || *oom) {
        return NULL;
    }
    if (ch->render_descs.chunk_size == 0) {
        /* Zeroed = uninitialised. A small block: a chunk renders a handful
         * of types (a descriptor is ~64 bytes), and every function chunk
         * with a print pays one. */
        velo_arena_init(&ch->render_descs, 1024);
    }
    velo_lang_render_desc_t *d = velo_arena_alloc_aligned(
        &ch->render_descs, sizeof *d, _Alignof(velo_lang_render_desc_t));
    if (d == NULL) {
        *oom = true;
        return NULL;
    }
    memset(d, 0, sizeof *d);
    if (ty->nullable) {
        /* A pointer-payload `T | None`: an OPTIONAL with no member
         * offsets, its slot the payload's pointer (0 = None; render.h). */
        velo_lang_type_t payload = *ty;
        payload.nullable = false;
        d->velo__kind = VELO_LT_OPTIONAL;
        d->velo__elem = render_desc_of(ch, &payload, oom);
        return d;
    }
    d->velo__kind = ty->kind;
    d->velo__elem = render_desc_of(ch, ty->elem, oom);
    d->velo__key = render_desc_of(ch, ty->key, oom);
    if (ty->kind == VELO_LT_TUPLE && ty->elems != NULL && ty->nelems > 0) {
        const velo_lang_render_desc_t **ps =
            (const velo_lang_render_desc_t **)velo_arena_alloc_aligned(
                &ch->render_descs, ty->nelems * sizeof *ps, _Alignof(void *));
        if (ps == NULL) {
            *oom = true;
            return NULL;
        }
        for (uint32_t i = 0; i < ty->nelems; i++) {
            ps[i] = render_desc_of(ch, ty->elems[i], oom);
        }
        d->velo__elems = ps;
        d->velo__nelems = ty->nelems;
    }
    if (ty->kind == VELO_LT_OPTIONAL) {
        /* The cell's members for the walker: the int32 tag at 0 (0 = None),
         * the payload word at 8, a bool payload one byte wide. */
        static const uint32_t k_cell_offsets[2] = {0, 8};
        static const uint8_t k_cell_widths[2] = {4, 8};
        static const uint8_t k_cell_widths_bool[2] = {4, 1};
        const velo_lang_type_t *pt = ty->elem;
        d->velo__offsets = k_cell_offsets;
        d->velo__widths = pt != NULL && pt->kind == VELO_LT_BOOL
                              ? k_cell_widths_bool
                              : k_cell_widths;
    }
    if (ty->sdecl != NULL) {
        /* The decl's own text: the `#Name` print spells for an opaque struct
         * (render.h), and what the VM's enum string form runs by. */
        d->velo__name =
            velo_ast_struct_shown_name(ty->sdecl, &d->velo__name_len);
        d->velo__ref = ty->sdecl;
        if (ty->kind == VELO_LT_ENUM) {
            d->velo__enum_form = (uint8_t)velo_lang_enum_str_form(ty->sdecl);
        }
    }
    return *oom ? NULL : d;
}

/* Append a borrowed type (into the checker's type arena, kept alive across
 * the VM run) to the chunk's print_types table -- a print() argument's, or
 * the type a COW / channel opcode keys on -- returning its offset, or -1 on
 * OOM (co->failed set). @p rendered: the entry is a print() argument, so
 * its render descriptor (render_desc_of) is built at the same offset of
 * print_descs; a COW / channel entry leaves that slot NULL (no render ever
 * reads it). A print argument's @p ty is recorded (the compiler requires
 * recorded types). */
int
store_print_type(compiler_t *co, const velo_lang_type_t *ty, bool rendered)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->nprint_types == ch->print_types_cap) {
        size_t newcap = ch->print_types_cap == 0 ? 8 : ch->print_types_cap * 2;
        const struct velo_lang_type **grown =
            (const struct velo_lang_type **)realloc((void *)ch->print_types,
                                                    newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->print_types = grown;
        const velo_lang_render_desc_t **dgrown =
            (const velo_lang_render_desc_t **)realloc((void *)ch->print_descs,
                                                      newcap * sizeof(*dgrown));
        if (dgrown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->print_descs = dgrown;
        ch->print_types_cap = newcap;
    }
    bool oom = false;
    const velo_lang_render_desc_t *d =
        rendered ? render_desc_of(ch, ty, &oom) : NULL;
    if (oom) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return -1;
    }
    ch->print_types[ch->nprint_types] = ty;
    ch->print_descs[ch->nprint_types] = d;
    return (int)ch->nprint_types++;
}

/* Emit a VELO_OP_COW_LOCAL privatising the foreign compound in local slot @p
 * slot, keyed on @p root's full static type (stored in print_types). The arg
 * packs slot (low 16) + the type offset (high 16); a program with >64K locals
 * or >64K per-chunk types cannot encode it — fail loudly rather than truncate.
 * A no-op on OOM (co->failed set by store_print_type). */
void
emit_cow_local(compiler_t *co, int slot, const velo_ast_node_t *root)
{
    int off = store_print_type(co, root->rtype, false);
    if (off < 0) {
        return; /* OOM */
    }
    if (slot > 0xFFFF || off > 0xFFFF) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, root,
                "too many locals or types to encode a copy-on-write");
        return;
    }
    emit(co, VELO_OP_COW_LOCAL, VELO_COW_LOCAL_ARG(slot, off));
}

/* The EQUALITY descriptor of @p ty: render_desc_of's shape
 * (kind, element, key, tuple positions) with every level resolved through
 * the active generic specialization (cc_resolve_tvar), since a clone's
 * recorded types keep their `[T]` nodes below the top level (`List[T]`'s
 * element). value_equal (vm.c) walks it in place of the values' tags. A
 * level that stays unresolved is a Debug abort in the walker (eq_kind_of,
 * measured never reached) and compares by identity in Release.
 * Arena-owned by the chunk (render_descs). */
static const velo_lang_render_desc_t *
eq_desc_of(velo_chunk_t *ch, const velo_lang_type_t *ty, bool *oom)
{
    ty = cc_resolve_tvar(ty);
    if (ty == NULL || *oom) {
        return NULL;
    }
    if (ch->render_descs.chunk_size == 0) {
        velo_arena_init(&ch->render_descs, 1024); /* as render_desc_of */
    }
    velo_lang_render_desc_t *d = velo_arena_alloc_aligned(
        &ch->render_descs, sizeof *d, _Alignof(velo_lang_render_desc_t));
    if (d == NULL) {
        *oom = true;
        return NULL;
    }
    memset(d, 0, sizeof *d);
    d->velo__kind = ty->kind;
    if (ty->kind == VELO_LT_OPTIONAL) {
        /* a by-value `T | None` cell: the payload's kind reads it */
        d->velo__elem = eq_desc_of(ch, ty->elem, oom);
        return *oom ? NULL : d;
    }
    if (ty->kind != VELO_LT_LIST && ty->kind != VELO_LT_SET &&
        ty->kind != VELO_LT_DICT && ty->kind != VELO_LT_TUPLE) {
        return d; /* a scalar: the kind is all the walk reads */
    }
    d->velo__elem = eq_desc_of(ch, ty->elem, oom);
    d->velo__key = eq_desc_of(ch, ty->key, oom);
    if (ty->kind == VELO_LT_TUPLE && ty->elems != NULL && ty->nelems > 0) {
        const velo_lang_render_desc_t **ps =
            (const velo_lang_render_desc_t **)velo_arena_alloc_aligned(
                &ch->render_descs, ty->nelems * sizeof *ps, _Alignof(void *));
        if (ps == NULL) {
            *oom = true;
            return NULL;
        }
        for (uint32_t i = 0; i < ty->nelems; i++) {
            ps[i] = eq_desc_of(ch, ty->elems[i], oom);
        }
        d->velo__elems = ps;
        d->velo__nelems = ty->nelems;
    }
    return *oom ? NULL : d;
}

/* Append a container `==`'s EQUALITY descriptor (eq_desc_of over the
 * operands' type @p ty) to the chunk's eq_descs table for VELO_OP_EQ_VALUE,
 * returning its offset, or -1 on OOM / offset overflow (co->failed set). */
int
store_eq_desc(compiler_t *co, const velo_lang_type_t *ty)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->neq_descs == ch->eq_descs_cap) {
        size_t newcap = ch->eq_descs_cap == 0 ? 8 : ch->eq_descs_cap * 2;
        const velo_lang_render_desc_t **grown =
            (const velo_lang_render_desc_t **)realloc((void *)ch->eq_descs,
                                                      newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->eq_descs = grown;
        ch->eq_descs_cap = newcap;
    }
    if (ch->neq_descs > (size_t)(INT32_MAX >> 1)) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, NULL,
                "too many container comparisons to encode");
        return -1;
    }
    bool oom = false;
    const velo_lang_render_desc_t *d = eq_desc_of(ch, ty, &oom);
    if (oom) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return -1;
    }
    ch->eq_descs[ch->neq_descs] = d;
    return (int)ch->neq_descs++;
}

/* Bake the static kinds of a native call's @p argc arguments into the chunk's
 * native_arg_kinds and return their offset (-1 on failure). The kinds come
 * from the argument nodes @p items, or -- a generated call with no source
 * nodes (a comprehension's append / add) -- from @p kinds; for a non-empty
 * argument list exactly one is non-NULL, so no argument is ever baked as an
 * unrecorded ANY. */
int
store_native_arg_kinds(compiler_t *co, const velo_ast_node_t *const *items,
                       const velo_lang_type_kind_t *kinds, size_t argc)
{
    assert(argc == 0 || (items != NULL) != (kinds != NULL));
    velo_chunk_t *ch = co->chunk;
    if (ch->nnative_arg_kinds > 0xFFFF) { /* the offset must fit 16 bits */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, NULL,
                "too many native-call arguments in one task");
        return -1;
    }
    int off = (int)ch->nnative_arg_kinds;
    for (size_t i = 0; i < argc; i++) {
        if (ch->nnative_arg_kinds == ch->native_arg_kinds_cap) {
            size_t newcap = ch->native_arg_kinds_cap == 0
                                ? 8
                                : ch->native_arg_kinds_cap * 2;
            velo_lang_type_kind_t *grown = (velo_lang_type_kind_t *)realloc(
                ch->native_arg_kinds, newcap * sizeof(*grown));
            if (grown == NULL) {
                co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
                return -1;
            }
            ch->native_arg_kinds = grown;
            ch->native_arg_kinds_cap = newcap;
        }
        /* The kind of what compile_expr LEAVES on the stack:
         * FLOAT for an int argument the checker marked widened, not
         * the node's own int -- the native reads the slot that is there. */
        ch->native_arg_kinds[ch->nnative_arg_kinds++] =
            items != NULL ? pushed_value_kind(items[i]) : kinds[i];
    }
    return off;
}

/* Register a struct declaration in the chunk's type-tag table (dedup by
 * pointer); returns its index (-1 on OOM). MAKE_STRUCT / MATCH_TYPE reference
 * it.
 */
int
add_sdecl(compiler_t *co, const velo_ast_node_t *sdecl)
{
    velo_chunk_t *ch = co->chunk;
    for (size_t i = 0; i < ch->nsdecls; i++) {
        if (ch->sdecls[i] == sdecl) {
            return (int)i;
        }
    }
    if (ch->nsdecls == ch->sdecls_cap) {
        size_t newcap = ch->sdecls_cap == 0 ? 4 : ch->sdecls_cap * 2;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)ch->sdecls, newcap * sizeof(const velo_ast_node_t *));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->sdecls = grown;
        ch->sdecls_cap = newcap;
    }
    ch->sdecls[ch->nsdecls] = sdecl;
    return (int)ch->nsdecls++;
}

/* Register a struct LAYOUT in the chunk's MAKE_STRUCT table (dedup by
 * pointer); returns its index (-1 on OOM). */
static int
add_slayout(compiler_t *co, const velo_lang_struct_layout_t *layout)
{
    velo_chunk_t *ch = co->chunk;
    for (size_t i = 0; i < ch->nslayouts; i++) {
        if (ch->slayouts[i] == layout) {
            return (int)i;
        }
    }
    if (ch->nslayouts == ch->slayouts_cap) {
        size_t newcap = ch->slayouts_cap == 0 ? 4 : ch->slayouts_cap * 2;
        const velo_lang_struct_layout_t **grown =
            (const velo_lang_struct_layout_t **)realloc(
                (void *)ch->slayouts, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->slayouts = grown;
        ch->slayouts_cap = newcap;
    }
    ch->slayouts[ch->nslayouts] = layout;
    return (int)ch->nslayouts++;
}

/* The MAKE_STRUCT stamp of the constructor @p node of @p sdecl, registered in
 * the chunk (its slayouts index; -1 on failure): the layout interned for the
 * ctor node's RECORDED type -- a generic decl's type arguments ride the
 * STRUCT rtype's elem/key slots (type.h), each resolved through the enclosing
 * specialization's substitution (cc_resolve_tvar, as every other recorded
 * type here is) so `make[int]()`'s `Box(x)` stamps `Box[int]`. An argument
 * that stays a type variable (or a ctor with no recorded type: unreachable)
 * leaves that parameter's fields VAR/ANY cells -- always
 * correct, never a guess (design §4.2) -- and the layout census counts it
 * (velo_lang_struct_layout_nvar; expected 0 for a checked program). */
const velo_lang_struct_layout_t *
layout_for(compiler_t *co, const velo_ast_node_t *sdecl,
           const velo_ast_node_t *node, const velo_lang_type_t *rt)
{
    if (co->layouts == NULL) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "struct construction needs a program (no layout table)");
        return NULL;
    }
    const velo_lang_type_t *targs[VELO_LANG_STRUCT_MAX_TPARAMS] = {NULL, NULL};
    size_t ntargs = 0;
    if (velo_ast_decl_is_generic(sdecl)) {
        ntargs = sdecl->c->items.count;
        if (ntargs > VELO_LANG_STRUCT_MAX_TPARAMS) {
            ntargs = VELO_LANG_STRUCT_MAX_TPARAMS;
        }
        if (rt != NULL && rt->kind == VELO_LT_STRUCT && rt->sdecl == sdecl) {
            targs[0] = cc_resolve_tvar(rt->elem);
            targs[1] = cc_resolve_tvar(rt->key);
            /* A resolved argument that is STILL a type variable is an
             * unresolved parameter: the layout's VAR cell, not a kind. */
            for (size_t j = 0; j < ntargs; j++) {
                if (targs[j] != NULL && targs[j]->kind == VELO_LT_VAR) {
                    targs[j] = NULL;
                }
            }
        }
    }
    const velo_lang_struct_layout_t *L =
        velo_lang_struct_layouts_intern(co->layouts, sdecl, targs, ntargs);
    if (L == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
    }
    return L;
}

/* The MAKE_STRUCT stamp of the constructor @p node of @p sdecl (see
 * layout_for), registered in the chunk: its slayouts index, -1 on failure. */
int
ctor_slayout(compiler_t *co, const velo_ast_node_t *sdecl,
             const velo_ast_node_t *node)
{
    const velo_lang_struct_layout_t *L =
        layout_for(co, sdecl, node, node->rtype);
    return L != NULL ? add_slayout(co, L) : -1;
}

/* Pack a GET_FIELD / SET_FIELD arg (DEC-560-2 (c)): the field
 * index (low 24 bits) with the SITE's static kind of the field (high 8 bits;
 * @p field_type is the recorded type of the `p.f` expression, resolved
 * through the specialization), which the VM cross-checks against the
 * object's layout in a Debug build. NULL -> VELO_LT_ANY, which the check
 * admits. */
int32_t
field_arg(compiler_t *co, const velo_ast_node_t *at, int index,
          const velo_lang_type_t *field_type)
{
    if (index < 0 || index > VELO_CONTAINER_MAX_COUNT) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, at, "field index out of range");
        return 0;
    }
    return VELO_CONTAINER_ARG(
        index, velo_lang_slot_kind_of_type(cc_resolve_tvar(field_type)));
}

/* Register a method-call descriptor (borrowed name slice + argc, incl. self) in
 * the chunk; returns its index (-1 on OOM). CALL_METHOD references it. */
int
add_mcall(compiler_t *co, const char *name, uint32_t name_len, int argc,
          int argslots)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->nmcalls == ch->mcalls_cap) {
        size_t newcap = ch->mcalls_cap == 0 ? 4 : ch->mcalls_cap * 2;
        struct velo_method_call *grown =
            realloc(ch->mcalls, newcap * sizeof(*ch->mcalls));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->mcalls = grown;
        ch->mcalls_cap = newcap;
    }
    ch->mcalls[ch->nmcalls] = (struct velo_method_call){
        .name = name, .name_len = name_len, .argc = argc, .argslots = argslots};
    return (int)ch->nmcalls++;
}

/* The method @p name of the struct / protocol / enum decl @p sdecl (its
 * `b` container), or NULL: what a method call's arguments are widened
 * against -- the checker's method_lookup, spelled here
 * because this file does not include the checker's internals. */
const velo_ast_node_t *
method_decl_of(const velo_ast_node_t *sdecl, const char *name, uint32_t len)
{
    if (sdecl == NULL || sdecl->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < sdecl->b->items.count; i++) {
        const velo_ast_node_t *m = sdecl->b->items.items[i];
        if (m->text_len == len && memcmp(m->text, name, len) == 0) {
            return m;
        }
    }
    return NULL;
}

/* Add already-unescaped @p src bytes as a chunk string literal (for reflection
 * strings, whose text is not a source lexeme); returns its index (-1 on OOM).
 */
int
add_raw_str_lit(compiler_t *co, const char *src, size_t len)
{
    char *bytes = malloc(len > 0 ? len : 1);
    if (bytes == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return -1;
    }
    memcpy(bytes, src, len);
    return store_str_lit(co, bytes, len);
}
