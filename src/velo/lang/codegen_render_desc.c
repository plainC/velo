/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* NATIVE RENDERING: descriptors, ops, and the print helper
 * (docs/rendering-convergence-design.md §4.1 / §5).
 *
 * The emitter interns ONE `static const velo_lang_render_desc_t` per
 * distinct type a `print` renders (velo/lang/render.h's descriptor, the
 * projection the VM bakes per print argument) and emits, after the
 * bodies, the program's `__str__` / enum string-form DISPATCHER, the
 * container BODY OP and the frame ENVIRONMENT behind a
 * `velo_lang_render_ops_t` record, and THE PRINT HELPER `velo__render_print`
 * (forward-declared ahead of the bodies by emit_render_print_decl): every
 * print site evaluates its arguments, packs them as 8-byte slots with the
 * indices of their descriptors, and calls it (cg_render_print_call). The
 * walk itself is render.h's -- the one copy both backends run; the
 * per-site compile-time walk (lower_render) is gone since S3.
 *
 * The descriptors mirror the old per-site dispatch EXACTLY -- the same ctype
 * for each child (ctype_of_type, a set-of-str's element is CT_STRING, a
 * str-keyed dict's key is CT_STRING with the recorded key type), the same
 * char/bytes split on the recorded type, the same `__str__` / enum callee --
 * so the gate's admission set is unchanged. Every type interned here was
 * admitted by render_type_ok, so nothing here declines. */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h" /* cg_has_file_sites */
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/meta.h" /* velo_lang_enum_str_form */
#include "velo/lang/type.h"
#include "velo/types.h"

/* One interned descriptor: its structural signature (the dedupe key) and the
 * C definition text written at the end of the unit, in intern order --
 * children are interned before their parent, so every reference is to an
 * already-defined object. */
struct cg_render_desc {
    const char *sig;
    const char *def;
    uint32_t id;
    struct cg_render_desc *next;
};

/* One dispatcher key: a struct with a `__str__` (strm != NULL) or an enum
 * with a string form. Its KEY (the descriptor's velo__ref) is its position +
 * 1, so a NULL ref means "no dispatch". @p mod / @p ty are the first render
 * site's, the arguments the dispatcher spells the callee with. */
struct cg_render_key {
    const velo_ast_node_t *decl;
    const velo_ast_node_t *strm; /* the struct's __str__; NULL for an enum */
    uint16_t mod;
    uint32_t key;
    struct cg_render_key *next;
};

/* printf into the codegen arena; NULL (and a latched OOM fail) on failure. */
static char *
rd_strf(cg_t *cg, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return NULL;
    }
    char *buf = velo_arena_alloc(&cg->cx_arena, (size_t)n + 1);
    if (buf == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return NULL;
    }
    va_start(ap, fmt);
    (void)vsnprintf(buf, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return buf;
}

/* The dispatcher key of @p decl (interning it on first sight). */
static uint32_t
rd_key(cg_t *cg, const velo_ast_node_t *decl, const velo_ast_node_t *strm,
       uint16_t mod)
{
    for (struct cg_render_key *k = cg->render_keys; k != NULL; k = k->next) {
        if (k->decl == decl) {
            return k->key;
        }
    }
    struct cg_render_key *k = velo_arena_alloc(&cg->cx_arena, sizeof *k);
    if (k == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return 0;
    }
    k->decl = decl;
    k->strm = strm;
    k->mod = mod;
    k->key = ++cg->n_render_keys;
    k->next = NULL;
    if (cg->render_keys_tail != NULL) {
        cg->render_keys_tail->next = k;
    } else {
        cg->render_keys = k;
    }
    cg->render_keys_tail = k;
    return k->key;
}

/* The id of the interned descriptor whose signature is @p sig, or
 * UINT32_MAX when none is interned yet. */
static uint32_t
rd_lookup(const cg_t *cg, const char *sig)
{
    for (const struct cg_render_desc *d = cg->render_descs; d != NULL;
         d = d->next) {
        if (strcmp(d->sig, sig) == 0) {
            return d->id;
        }
    }
    return UINT32_MAX;
}

static void
rd_append(cg_t *cg, const char *sig, const char *def, uint32_t id)
{
    struct cg_render_desc *d = velo_arena_alloc(&cg->cx_arena, sizeof *d);
    if (d == NULL || sig == NULL || def == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return;
    }
    d->sig = sig;
    d->def = def;
    d->id = id;
    d->next = NULL;
    if (cg->render_descs_tail != NULL) {
        cg->render_descs_tail->next = d;
    } else {
        cg->render_descs = d;
    }
    cg->render_descs_tail = d;
}

/* An UNBOUNDED text builder in the codegen arena: every descriptor's
 * signature and definition grow with the type (a tuple's arity times its
 * ~95-byte shape name, a sum's variant count), so no fixed buffer may hold
 * them -- a cap here would turn a program the base emitted into an emit
 * error. Growth abandons the old block to the arena (freed wholesale). An OOM
 * latches cg_fail and sets @c oom. */
typedef struct {
    cg_t *cg;
    char *p;
    size_t len;
    size_t cap;
    bool oom;
} rd_buf_t;

static void
rd_buf_add(rd_buf_t *b, const char *fmt, ...)
{
    if (b->oom) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        b->oom = true;
        cg_fail(b->cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return;
    }
    if (b->len + (size_t)n + 1 > b->cap) {
        size_t cap = b->cap == 0 ? 256 : b->cap;
        while (cap < b->len + (size_t)n + 1) {
            cap *= 2;
        }
        char *np = velo_arena_alloc(&b->cg->cx_arena, cap);
        if (np == NULL) {
            b->oom = true;
            cg_fail(b->cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return;
        }
        if (b->len > 0) {
            memcpy(np, b->p, b->len);
        }
        b->p = np;
        b->cap = cap;
    }
    va_start(ap, fmt);
    (void)vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)n;
}

/* A leaf / named descriptor: kind, optional children, name, ref key and
 * enum form. Interned by its own field values. */
static uint32_t
rd_simple(cg_t *cg, const char *kind, uint32_t elem, uint32_t key,
          const char *name, uint32_t name_len, uint32_t ref, uint8_t form)
{
    char *sig = rd_strf(cg, "%s|%u|%u|%.*s|%u|%u", kind, elem, key,
                        (int)name_len, name != NULL ? name : "", ref, form);
    if (sig == NULL) {
        return UINT32_MAX;
    }
    uint32_t id = rd_lookup(cg, sig);
    if (id != UINT32_MAX) {
        return id;
    }
    id = cg->n_render_descs++;
    rd_buf_t def = {.cg = cg};
    rd_buf_add(&def,
               "static const velo_lang_render_desc_t velo__rd%u = "
               "{.velo__kind = %s",
               id, kind);
    if (elem != UINT32_MAX) {
        rd_buf_add(&def, ", .velo__elem = &velo__rd%u", elem);
    }
    if (key != UINT32_MAX) {
        rd_buf_add(&def, ", .velo__key = &velo__rd%u", key);
    }
    if (name != NULL) {
        rd_buf_add(&def, ", .velo__name = \"%.*s\", .velo__name_len = %u",
                   (int)name_len, name, name_len);
    }
    if (ref != 0) {
        rd_buf_add(&def, ", .velo__ref = (const void *)(uintptr_t)%u", ref);
    }
    if (form != 0) {
        rd_buf_add(&def, ", .velo__enum_form = %u", (unsigned)form);
    }
    rd_buf_add(&def, "%s", "};\n");
    if (def.oom) {
        return UINT32_MAX;
    }
    rd_append(cg, sig, def.p, id);
    return id;
}

/* The descriptor of a struct declaration @p sd rendered from module @p mod:
 * `#Name` (its shown name, velo_ast_struct_shown_name) and, when it declares
 * a `__str__`, its dispatcher key. Interned by name, so two clones shown
 * alike with no `__str__` share one (it is only rendered). */
static uint32_t
rd_struct(cg_t *cg, uint16_t mod, const velo_ast_node_t *sd)
{
    if (sd == NULL) {
        return rd_simple(cg, "VELO_LT_STRUCT", UINT32_MAX, UINT32_MAX, NULL, 0,
                         0, 0);
    }
    const velo_ast_node_t *strm = method_of(sd, "__str__", 7);
    uint32_t ref = strm != NULL ? rd_key(cg, sd, strm, mod) : 0;
    uint32_t nlen = 0;
    const char *nm = velo_ast_struct_shown_name(sd, &nlen);
    return rd_simple(cg, "VELO_LT_STRUCT", UINT32_MAX, UINT32_MAX, nm, nlen,
                     ref, 0);
}

static uint32_t rd_intern(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                          const struct velo_lang_type *ty);

/* A by-value tuple (CT_TUPLE): its per-position descriptors and the byte
 * offset of each position in the emitted `velo_cgtup…` record. */
static uint32_t
rd_tuple(cg_t *cg, uint16_t mod, const struct velo_lang_type *ty)
{
    char tname[CG_CNAME_BUF_MAX];
    if (ty == NULL || ty->elems == NULL || ty->nelems == 0 ||
        !tup_cname_buf(cg, ty, tname, sizeof tname)) {
        /* render_type_ok declined this shape: unreachable. */
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a tuple shape could not be named for a render descriptor");
        return UINT32_MAX;
    }
    uint32_t *ids =
        velo_arena_alloc(&cg->cx_arena, (size_t)ty->nelems * sizeof *ids);
    if (ids == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return UINT32_MAX;
    }
    rd_buf_t sig = {.cg = cg};
    rd_buf_add(&sig, "T|%s", tname);
    for (uint32_t i = 0; i < ty->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(ty->elems[i]);
        ids[i] = rd_intern(cg, mod, ctype_of_type(pos), pos);
        if (ids[i] == UINT32_MAX) {
            return UINT32_MAX;
        }
        rd_buf_add(&sig, "|%u", ids[i]);
    }
    if (sig.oom) {
        return UINT32_MAX;
    }
    uint32_t id = rd_lookup(cg, sig.p);
    if (id != UINT32_MAX) {
        return id;
    }
    id = cg->n_render_descs++;
    rd_buf_t def = {.cg = cg};
    rd_buf_add(&def,
               "static const velo_lang_render_desc_t *const velo__rd%u_e[] = "
               "{",
               id);
    for (uint32_t i = 0; i < ty->nelems; i++) {
        rd_buf_add(&def, "%s&velo__rd%u", i > 0 ? ", " : "", ids[i]);
    }
    rd_buf_add(&def, "};\nstatic const uint32_t velo__rd%u_o[] = {", id);
    for (uint32_t i = 0; i < ty->nelems; i++) {
        rd_buf_add(&def, "%s(uint32_t)offsetof(%s, velo__p%u)",
                   i > 0 ? ", " : "", tname, i);
    }
    /* Each position's C width: an ENUM member is the C
     * enum's own size (4, or 8 for a wide int64_t enum), which the walker
     * cannot know -- `sizeof` of the member itself, never assumed. */
    rd_buf_add(&def, "};\nstatic const uint8_t velo__rd%u_w[] = {", id);
    for (uint32_t i = 0; i < ty->nelems; i++) {
        rd_buf_add(&def, "%s(uint8_t)sizeof(((%s *)0)->velo__p%u)",
                   i > 0 ? ", " : "", tname, i);
    }
    rd_buf_add(&def,
               "};\nstatic const velo_lang_render_desc_t velo__rd%u = "
               "{.velo__kind = VELO_LT_TUPLE, .velo__elems = velo__rd%u_e, "
               ".velo__nelems = %u, .velo__offsets = velo__rd%u_o, "
               ".velo__widths = velo__rd%u_w};\n",
               id, id, ty->nelems, id, id);
    if (def.oom) {
        return UINT32_MAX;
    }
    rd_append(cg, sig.p, def.p, id);
    cg->render_has_tuple = true;
    return id;
}

/* A `T | None` (CT_OPTIONAL): the payload's descriptor and the two members
 * of the `velo_cgopt_…` record, position 0 the presence, 1 the value
 * (render.h's VELO_LT_OPTIONAL arm). */
static uint32_t
rd_optional(cg_t *cg, uint16_t mod, const struct velo_lang_type *ty)
{
    char oname[CG_CNAME_BUF_MAX];
    if (ty == NULL || !opt_cname_buf(cg, ty, oname, sizeof oname)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "an optional could not be named for a render descriptor");
        return UINT32_MAX;
    }
    const struct velo_lang_type *pt = tsubst_resolve(ty->elem);
    uint32_t pid = rd_intern(cg, mod, ctype_of_type(pt), pt);
    if (pid == UINT32_MAX) {
        return UINT32_MAX;
    }
    rd_buf_t sig = {.cg = cg};
    rd_buf_add(&sig, "O|%s|%u", oname, pid);
    if (sig.oom) {
        return UINT32_MAX;
    }
    uint32_t id = rd_lookup(cg, sig.p);
    if (id != UINT32_MAX) {
        return id;
    }
    id = cg->n_render_descs++;
    rd_buf_t def = {.cg = cg};
    rd_buf_add(
        &def,
        "static const uint32_t velo__rd%u_o[] = {(uint32_t)offsetof(%s, "
        "velo__present), (uint32_t)offsetof(%s, velo__value)};\n"
        "static const uint8_t velo__rd%u_w[] = {(uint8_t)sizeof(((%s "
        "*)0)->velo__present), (uint8_t)sizeof(((%s "
        "*)0)->velo__value)};\n"
        "static const velo_lang_render_desc_t velo__rd%u = "
        "{.velo__kind = VELO_LT_OPTIONAL, .velo__elem = &velo__rd%u, "
        ".velo__offsets = velo__rd%u_o, .velo__widths = velo__rd%u_w};\n",
        id, oname, oname, id, oname, oname, id, pid, id, id);
    if (def.oom) {
        return UINT32_MAX;
    }
    rd_append(cg, sig.p, def.p, id);
    return id;
}

/* A sum value (CT_SUM over a SUM): its variant table on `elems`, indexed by
 * the native cell's tag (struct_index, the tag every sum dispatch uses),
 * NULL in the holes. Deduped on the declaration plus its variants' ids. */
static uint32_t
rd_sum(cg_t *cg, uint16_t mod, const struct velo_lang_type *ty)
{
    const velo_ast_node_t *sumdecl = sum_decl_of_type(ty);
    if (sumdecl == NULL) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a sum value could not be named for a render descriptor");
        return UINT32_MAX;
    }
    rd_buf_t sig = {.cg = cg};
    rd_buf_t elems = {.cg = cg};
    rd_buf_add(&sig, "U|%p", (const void *)sumdecl);
    rd_buf_add(&elems, "%s", "");
    int32_t maxtag = -1;
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vs =
            find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
        int32_t tag = vs != NULL ? struct_index(cg, vs) : -1;
        if (tag < 0) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a sum variant could not be resolved for a render "
                    "descriptor");
            return UINT32_MAX;
        }
        uint32_t vid = rd_struct(cg, mod, vs);
        if (vid == UINT32_MAX) {
            return UINT32_MAX;
        }
        maxtag = tag > maxtag ? tag : maxtag;
        rd_buf_add(&sig, "|%d=%u", tag, vid);
        rd_buf_add(&elems, "%s[%d] = &velo__rd%u", i > 0 ? ", " : "", tag, vid);
    }
    if (sig.oom || elems.oom || maxtag < 0) {
        if (maxtag < 0) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a sum with no variants has no render descriptor");
        }
        return UINT32_MAX;
    }
    uint32_t id = rd_lookup(cg, sig.p);
    if (id != UINT32_MAX) {
        return id;
    }
    id = cg->n_render_descs++;
    uint32_t n = (uint32_t)maxtag + 1;
    rd_buf_t def = {.cg = cg};
    rd_buf_add(&def,
               "static const velo_lang_render_desc_t *const velo__rd%u_e[%u] = "
               "{%s};\n"
               "static const velo_lang_render_desc_t velo__rd%u = "
               "{.velo__kind = VELO_LT_SUM, .velo__elems = velo__rd%u_e, "
               ".velo__nelems = %u, .velo__name = \"%.*s\", "
               ".velo__name_len = %u};\n",
               id, n, elems.p, id, id, n, (int)sumdecl->text_len, sumdecl->text,
               sumdecl->text_len);
    if (def.oom) {
        return UINT32_MAX;
    }
    rd_append(cg, sig.p, def.p, id);
    return id;
}

/* The descriptor of a value of ctype @p ct / recorded type @p ty, mirroring
 * render_type_ok's admitted arms one for one. UINT32_MAX after a failure
 * (latched). */
static uint32_t
rd_intern(cg_t *cg, uint16_t mod, cg_ctype_t ct,
          const struct velo_lang_type *ty)
{
    const struct velo_lang_type *rty = ty != NULL ? tsubst_resolve(ty) : NULL;
    if (rty != NULL && rty->nullable) {
        /* A POINTER-payload `T | None`: an OPTIONAL with no member offsets,
         * its slot the payload's pointer (NULL = None; render.h). */
        struct velo_lang_type payload = *rty;
        payload.nullable = false;
        uint32_t pid = rd_intern(cg, mod, ct, &payload);
        return pid == UINT32_MAX ? UINT32_MAX
                                 : rd_simple(cg, "VELO_LT_OPTIONAL", pid,
                                             UINT32_MAX, NULL, 0, 0, 0);
    }
    switch (ct) {
    case CT_INT:
    case CT_ENUM:
        if (rty != NULL && rty->kind == VELO_LT_CHAR) {
            return rd_simple(cg, "VELO_LT_CHAR", UINT32_MAX, UINT32_MAX, NULL,
                             0, 0, 0);
        }
        if (ct == CT_ENUM && rty != NULL && rty->sdecl != NULL) {
            velo_enum_str_form_t form = velo_lang_enum_str_form(rty->sdecl);
            uint32_t ref = form != VELO_ENUM_STR_NONE
                               ? rd_key(cg, rty->sdecl, NULL, mod)
                               : 0;
            return rd_simple(cg, "VELO_LT_ENUM", UINT32_MAX, UINT32_MAX,
                             rty->sdecl->text, rty->sdecl->text_len, ref,
                             (uint8_t)form);
        }
        return rd_simple(cg, ct == CT_ENUM ? "VELO_LT_ENUM" : "VELO_LT_INT",
                         UINT32_MAX, UINT32_MAX, NULL, 0, 0, 0);
    case CT_FLOAT:
        return rd_simple(cg, "VELO_LT_FLOAT", UINT32_MAX, UINT32_MAX, NULL, 0,
                         0, 0);
    case CT_BOOL:
        return rd_simple(cg, "VELO_LT_BOOL", UINT32_MAX, UINT32_MAX, NULL, 0, 0,
                         0);
    case CT_STRING:
        return rd_simple(cg,
                         type_is_bytes(ty) ? "VELO_LT_BYTES" : "VELO_LT_STRING",
                         UINT32_MAX, UINT32_MAX, NULL, 0, 0, 0);
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT: {
        const struct velo_lang_type *elem =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        cg_ctype_t ect = ct == CT_SET_STR ? CT_STRING : ctype_of_type(elem);
        uint32_t e = rd_intern(cg, mod, ect, elem);
        if (e == UINT32_MAX) {
            return UINT32_MAX;
        }
        cg->render_has_list = true;
        return rd_simple(cg, ct == CT_LIST_I64 ? "VELO_LT_LIST" : "VELO_LT_SET",
                         e, UINT32_MAX, NULL, 0, 0, 0);
    }
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT: {
        const struct velo_lang_type *key =
            ty != NULL ? tsubst_resolve(ty->key) : NULL;
        const struct velo_lang_type *val =
            ty != NULL ? tsubst_resolve(ty->elem) : NULL;
        uint32_t k = rd_intern(
            cg, mod, ct == CT_DICT_SI ? CT_STRING : ctype_of_type(key), key);
        uint32_t v = k != UINT32_MAX
                         ? rd_intern(cg, mod, ctype_of_type(val), val)
                         : UINT32_MAX;
        if (v == UINT32_MAX) {
            return UINT32_MAX;
        }
        /* The body op tells the two column types apart by the KEY's
         * descriptor kind (rd_emit_body_of): a CT_DICT_SI key is interned as
         * CT_STRING, so it is STRING or BYTES, or a pointer optional over one
         * (`str | None`), and no other dict's key is. */
        if (ct == CT_DICT_SI) {
            cg->render_has_dict_str = true;
        } else {
            cg->render_has_dict_int = true;
        }
        return rd_simple(cg, "VELO_LT_DICT", v, k, NULL, 0, 0, 0);
    }
    case CT_TUPLE:
        return rd_tuple(cg, mod, ty);
    case CT_OPTIONAL:
        return rd_optional(cg, mod, ty);
    case CT_STRUCT:
        return rd_struct(cg, mod, rty != NULL ? rty->sdecl : NULL);
    case CT_SUM:
        return rd_sum(cg, mod, ty);
    case CT_FUNC:
        /* `<function>`: the walker's VELO_LT_FUNC arm never reads the slot. */
        return rd_simple(cg, "VELO_LT_FUNC", UINT32_MAX, UINT32_MAX, NULL, 0, 0,
                         0);
    default:
        /* render_type_ok declined every other shape: unreachable. */
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "a render descriptor was asked for an unrenderable type");
        return UINT32_MAX;
    }
}

uint32_t
cg_render_desc_intern(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                      const struct velo_lang_type *ty)
{
    if (cg->failed) {
        return UINT32_MAX;
    }
    return rd_intern(cg, mod, ct, ty);
}

uint32_t
cg_render_desc_struct(cg_t *cg, uint16_t mod, const velo_ast_node_t *sd)
{
    if (cg->failed) {
        return UINT32_MAX;
    }
    return rd_struct(cg, mod, sd);
}

uint32_t
cg_render_desc_none(cg_t *cg)
{
    if (cg->failed) {
        return UINT32_MAX;
    }
    return rd_simple(cg, "VELO_LT_NONE", UINT32_MAX, UINT32_MAX, NULL, 0, 0, 0);
}

/* THE FRAME a render callback needs: the native calling convention's
 * leading pool/latch members (arena, files, chans, sockets, err -- the
 * same list, in the same order, as every native fn's own signature,
 * codegen_task.c), as ONE table so the four spellings below cannot drift:
 * the print helper's parameters and the environment record's members (C
 * declarations), the print site's arguments (the frame's own names), and
 * the dispatcher's arguments (read back out of the environment). */
typedef enum {
    RD_FRAME_PARAM,   /* `velo_arena_t *velo__arena, ` */
    RD_FRAME_MEMBER,  /* `    velo_arena_t *velo__arena;\n` */
    RD_FRAME_ARG,     /* `velo__arena, ` */
    RD_FRAME_ENV_ARG, /* `velo__env->velo__arena, ` */
    RD_FRAME_FIELD,   /* `&velo__t->velo__arena, ` (main's task fields) */
} rd_frame_form_t;

static bool
rd_frame(cg_t *cg, cx_node_t *seq, rd_frame_form_t form)
{
    static const struct {
        const char *type;
        const char *name;
        const char *field; /* main's task-struct member it aliases */
    } rows[] = {
        {"velo_arena_t *", "velo__arena", "velo__arena"},
        {"velo_lang_file_pool_t *", "velo__files", "velo__files"},
        {"velo_chan_pool_t *", "velo__chans", "velo__chans"},
        {"velo_lang_socket_pool_t *", "velo__sockets", "velo__sockets"},
        {"velo_error_code_t *", "velo__err", "velo__status"},
    };
    const bool on[] = {native_uses_arena(cg), cg->native_has_files,
                       cg->native_has_channels, cg->native_has_sockets,
                       cg->native_has_fallible};
    bool any = false;
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        if (!on[i]) {
            continue;
        }
        any = true;
        switch (form) {
        case RD_FRAME_PARAM:
            cx_push(cg, seq,
                    cx_textf(cg, "%s%s, ", rows[i].type, rows[i].name));
            break;
        case RD_FRAME_MEMBER:
            cx_push(cg, seq,
                    cx_textf(cg, "    %s%s;\n", rows[i].type, rows[i].name));
            break;
        case RD_FRAME_ARG:
            cx_push(cg, seq, cx_textf(cg, "%s, ", rows[i].name));
            break;
        case RD_FRAME_ENV_ARG:
            cx_push(cg, seq, cx_textf(cg, "velo__env->%s, ", rows[i].name));
            break;
        case RD_FRAME_FIELD:
            /* The FIELD, never the alias: main's error line renders after
             * `velo__terminate:`, which the TERMINATING arm jumps to over
             * the aliases' declarations. */
            cx_push(cg, seq, cx_textf(cg, "&velo__t->%s, ", rows[i].field));
            break;
        }
    }
    return any;
}

/* The native calling convention's leading arguments, read from the dispatch
 * environment. */
static void
rd_env_args(cg_t *cg, cx_node_t *seq)
{
    (void)rd_frame(cg, seq, RD_FRAME_ENV_ARG);
}

/* Does the print helper take `velo__park`, a print at a FILE PARK SITE
 * staging its `file=` line for the site's drain? Read by rd_print_params,
 * cg_render_print_call and rd_emit_print_def. Under the pipe latch every
 * print stages already. */
static bool
rd_print_takes_park(const cg_t *cg)
{
    return cg->native_has_files && !cg->native_has_pipe &&
           cg_has_file_sites(cg);
}

/* Does the print helper take `velo__nopark`, a print the VM runs without
 * parking (cg_io_no_park) writing in place under the pipe latch? Read by
 * rd_print_params, cg_render_print_call and rd_emit_print_def. */
static bool
rd_print_takes_nopark(const cg_t *cg)
{
    return cg->native_has_pipe && cg_io_no_park_count(cg) > 0;
}

/* The print helper's parameter list after its frame members: the `file=`
 * target (only a unit with files has the type), then the line itself. */
static void
rd_print_params(cg_t *cg, cx_node_t *seq)
{
    cx_push(cg, seq, cx_text(cg, "velo__render_print("));
    (void)rd_frame(cg, seq, RD_FRAME_PARAM);
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, "struct velo_lang_file *velo__pf, "));
    }
    if (rd_print_takes_park(cg)) {
        cx_push(cg, seq, cx_text(cg, "bool velo__park, "));
    }
    if (rd_print_takes_nopark(cg)) {
        cx_push(cg, seq, cx_text(cg, "bool velo__nopark, "));
    }
    cx_push(cg, seq,
            cx_text(cg, "const uint32_t *velo__ix, const int64_t *velo__slots, "
                        "size_t velo__n, const velo_cgstr *velo__sep, "
                        "const velo_cgstr *velo__end)"));
}

void
emit_render_print_decl(cg_t *cg)
{
    if (cg->failed || !cg->native_has_print) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* Every print line renders through the one walker "
                        "(velo/lang/render.h)\n"
                        " * into one buffer and ONE write; "
                        "defined after the\n"
                        " * bodies, beside the descriptors it indexes. */\n"
                        "static void "));
    rd_print_params(cg, seq);
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_write(cg, seq);
    cg->render_print_declared = true;
}

cx_node_t *
cg_render_print_call(cg_t *cg, const char *pf, const char *ix,
                     const char *slots, size_t n, const char *sep,
                     const char *end)
{
    cg->render_print_called = true;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo__render_print("));
    (void)rd_frame(cg, seq, RD_FRAME_ARG);
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_textf(cg, "%s, ", pf != NULL ? pf : "NULL"));
    }
    if (rd_print_takes_park(cg)) {
        cx_push(
            cg, seq,
            cx_text(cg, cg->io_park_stmt && pf != NULL ? "true, " : "false, "));
    }
    if (rd_print_takes_nopark(cg)) {
        cx_push(cg, seq,
                cx_text(cg, cg->nopark_print_site ? "true, " : "false, "));
    }
    cx_push(cg, seq,
            cx_textf(cg, "%s, %s, %zu, %s, %s);\n", ix, slots, n, sep, end));
    return seq;
}

/* `str(container)`'s helper parameter list: the frame, the descriptor's
 * index and the value's 8-byte slot. */
static void
rd_str_params(cg_t *cg, cx_node_t *seq)
{
    cx_push(cg, seq, cx_text(cg, "velo__render_str("));
    (void)rd_frame(cg, seq, RD_FRAME_PARAM);
    cx_push(cg, seq, cx_text(cg, "uint32_t velo__ix, int64_t velo__slot)"));
}

void
emit_render_str_decl(cg_t *cg)
{
    if (cg->failed || !cg->native_has_str_render) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* str() of a List / Set / Dict renders through the "
                        "one walker\n"
                        " * (velo/lang/render.h) into a fresh arena str; "
                        "defined after the\n"
                        " * bodies, beside the descriptors it indexes. */\n"
                        "static velo_cgstr *"));
    rd_str_params(cg, seq);
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_write(cg, seq);
    cg->render_str_declared = true;
}

cx_node_t *
cg_render_str_call(cg_t *cg, const char *ix)
{
    if (!cg->render_str_declared) {
        /* the program scan under-counted: decline, never call an undeclared
         * helper */
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "str() of a container without its render helper declared");
        return cx_text(cg, "");
    }
    cg->render_str_called = true;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo__render_str("));
    (void)rd_frame(cg, seq, RD_FRAME_ARG);
    cx_push(cg, seq, cx_textf(cg, "%s, ", ix));
    return seq;
}

/* main's error-line helper's parameter list. */
static void
rd_main_error_params(cg_t *cg, cx_node_t *seq)
{
    cx_push(cg, seq, cx_text(cg, "velo__render_main_error("));
    (void)rd_frame(cg, seq, RD_FRAME_PARAM);
    cx_push(cg, seq,
            cx_text(cg, "const void *velo__obj, uint32_t velo__ix, "
                        "bool velo__has_str, "
                        "const velo_cgstr *velo__text)"));
}

void
emit_render_main_error_decl(cg_t *cg)
{
    if (cg->failed || !cg->native_has_main_error) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* main's error line renders through the one walker "
                        "(velo/lang/render.h);\n"
                        " * defined after the bodies, beside "
                        "the descriptors. */\n"
                        "static char *"));
    rd_main_error_params(cg, seq);
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_write(cg, seq);
    cg->render_main_error_declared = true;
}

cx_node_t *
cg_render_main_error_call(cg_t *cg, uint32_t ix, const velo_ast_node_t *edecl,
                          bool has_str)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "velo__t->velo__err_msg = velo__render_main_error("));
    (void)rd_frame(cg, seq, RD_FRAME_FIELD);
    cx_push(cg, seq,
            cx_textf(cg, "velo__t->velo__result.velo__err.velo__obj, %u, %s, ",
                     ix, has_str ? "true" : "false"));
    if (!has_str && velo_ast_is_ambient_error(edecl)) {
        /* An ambient error struct's first field is its `str` text. */
        const velo_ast_node_t *f0 = edecl->items.items[0];
        cx_push(cg, seq, cx_text(cg, "((struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, edecl->mod_id, edecl,
                             NULL, NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, " *)velo__t->velo__result.velo__err.velo__obj)->"));
        cx_push(cg, seq, cx_ident(cg, f0->text, f0->text_len));
    } else {
        cx_push(cg, seq, cx_text(cg, "NULL"));
    }
    cx_push(cg, seq, cx_text(cg, ");\n"));
    return seq;
}

/* One dispatcher: `switch (key)` over the program's struct `__str__`s
 * (@p want_struct) or enum string forms, each call's text written into the
 * sink. Emitted only when it has a case. */
static bool
rd_emit_dispatcher(cg_t *cg, cx_node_t *seq, bool want_struct)
{
    bool any = false;
    for (const struct cg_render_key *k = cg->render_keys; k != NULL;
         k = k->next) {
        if ((k->strm != NULL) != want_struct) {
            continue;
        }
        cx_node_t *callee =
            want_struct ? cx_member_cname(cg, cg->user_prefix, k->mod, k->decl,
                                          k->strm->text, k->strm->text_len)
                        : enum_str_callee(cg, k->decl);
        if (callee == NULL) {
            return false;
        }
        if (!any) {
            cx_push(cg, seq,
                    cx_text(cg, want_struct
                                    ? "static bool\n"
                                      "velo__render_str_struct(void "
                                      "*velo__ctx, velo_lang_render_sink_t "
                                      "*velo__sink, const "
                                      "velo_lang_render_desc_t *velo__d, "
                                      "const void *velo__obj)\n"
                                    : "static bool\n"
                                      "velo__render_str_enum(void *velo__ctx, "
                                      "velo_lang_render_sink_t *velo__sink, "
                                      "const velo_lang_render_desc_t "
                                      "*velo__d, int64_t velo__v)\n"));
            cx_push(cg, seq,
                    cx_text(cg, "{\n"
                                "    velo__render_env_t *velo__env = "
                                "(velo__render_env_t *)velo__ctx;\n"
                                "    (void)velo__env;\n"
                                "    velo_cgstr *velo__s = NULL;\n"
                                "    switch ((uintptr_t)velo__d->velo__ref) "
                                "{\n"));
            any = true;
        }
        cx_push(cg, seq,
                cx_textf(cg, "    case %u:\n        velo__s = ", k->key));
        cx_push(cg, seq, callee);
        cx_push(cg, seq, cx_text(cg, "("));
        rd_env_args(cg, seq);
        cx_push(cg, seq,
                cx_text(cg, want_struct
                                ? "(void *)velo__obj);\n        break;\n"
                                : "velo__v);\n        break;\n"));
    }
    if (any) {
        cx_push(cg, seq,
                cx_text(cg, "    default:\n"
                            "        return false;\n"
                            "    }\n"
                            "    if (velo__s != NULL) {\n"
                            "        velo_lang_sink_write(velo__sink, "
                            "velo__s->velo__bytes, "
                            "(size_t)velo__s->velo__len);\n"
                            "    }\n"
                            "    return true;\n"
                            "}\n\n"));
    }
    return any;
}

/* THE BODY OP (docs/rendering-convergence-design.md §4.1
 * gap (a)): native's container slot IS the body -- a `velo_list_i64 *`, a
 * `velo_cgdict *` / `velo_cgdict_ii *`, or (a tuple) the address of its
 * by-value record -- so the op hands the walker the columns straight from
 * the slot, with no owner word to step over (the VM's wrapper has one). One
 * arm per container kind the unit's descriptors reach (cg->render_has_*),
 * so it never names a type the unit does not define. Emitted only when an
 * arm exists; the ops record names it then. */
static bool
rd_emit_body_of(cg_t *cg, cx_node_t *seq)
{
    if (!cg->render_has_list && !cg->render_has_dict_str &&
        !cg->render_has_dict_int && !cg->render_has_tuple) {
        return false;
    }
    cx_push(cg, seq,
            cx_text(cg, "static void\n"
                        "velo__render_body_of(void *velo__ctx, const "
                        "velo_lang_render_desc_t *velo__d, int64_t "
                        "velo__slot, velo_lang_render_body_t *velo__out)\n"
                        "{\n"
                        "    (void)velo__ctx;\n"
                        "    switch (velo__d->velo__kind) {\n"));
    if (cg->render_has_list) {
        cx_push(cg, seq,
                cx_text(cg, "    case VELO_LT_LIST:\n"
                            "    case VELO_LT_SET: {\n"
                            "        const velo_list_i64 *velo__l = (const "
                            "velo_list_i64 *)(uintptr_t)velo__slot;\n"
                            "        velo__out->velo__items = "
                            "velo__l->velo__items;\n"
                            "        velo__out->velo__len = "
                            "velo__l->velo__len;\n"
                            "        return;\n"
                            "    }\n"));
    }
    if (cg->render_has_dict_str || cg->render_has_dict_int) {
        cx_push(cg, seq, cx_text(cg, "    case VELO_LT_DICT:\n"));
        if (cg->render_has_dict_str) {
            cx_push(cg, seq,
                    cx_text(cg, "        if (velo__d->velo__key->velo__kind == "
                                "VELO_LT_STRING || "
                                "velo__d->velo__key->velo__kind == "
                                "VELO_LT_BYTES || "
                                "velo_lang_render_desc_is_ptr_optional("
                                "velo__d->velo__key)) {\n"
                                "            const velo_cgdict *velo__m = "
                                "(const velo_cgdict *)(uintptr_t)"
                                "velo__slot;\n"
                                "            velo__out->velo__items = "
                                "velo__m->velo__keys;\n"
                                "            velo__out->velo__values = "
                                "velo__m->velo__values;\n"
                                "            velo__out->velo__len = "
                                "velo__m->velo__len;\n"
                                "            return;\n"
                                "        }\n"));
        }
        if (cg->render_has_dict_int) {
            cx_push(cg, seq,
                    cx_text(cg, "        {\n"
                                "            const velo_cgdict_ii *velo__m = "
                                "(const velo_cgdict_ii *)(uintptr_t)"
                                "velo__slot;\n"
                                "            velo__out->velo__items = "
                                "velo__m->velo__keys;\n"
                                "            velo__out->velo__values = "
                                "velo__m->velo__values;\n"
                                "            velo__out->velo__len = "
                                "velo__m->velo__len;\n"
                                "        }\n"));
        }
        cx_push(cg, seq, cx_text(cg, "        return;\n"));
    }
    if (cg->render_has_tuple) {
        /* A by-value record: the slot is its address (a top-level print
         * temp's, or the arena record a container slot points at); the
         * descriptor's offsets and widths place each position. Handed over
         * UNTYPED: the record may be 1- or 4-aligned, so it is
         * never converted to `const int64_t *`. */
        cx_push(cg, seq,
                cx_text(cg, "    case VELO_LT_TUPLE:\n"
                            "        velo__out->velo__record = (const void "
                            "*)(uintptr_t)velo__slot;\n"
                            "        velo__out->velo__len = "
                            "(int64_t)velo__d->velo__nelems;\n"
                            "        return;\n"));
    }
    cx_push(cg, seq,
            cx_text(cg, "    default:\n"
                        "        return;\n"
                        "    }\n"
                        "}\n\n"));
    return true;
}

/* THE PRINT HELPER's definition: the one place a native
 * print line is rendered and written. It binds the frame into the
 * environment record, COPIES the ops record and points its ctx at that
 * record before any callback can run (the record itself is a `static
 * const` with no ctx), renders the whole line through the walker into a
 * stack-first sink, and writes it with ONE write -- only when nothing
 * faulted (a `__str__` fault latches velo__err: nothing of the line is
 * written) and the sink did not run out of memory (an OOM is
 * the line's fault in a fallible unit; elsewhere the
 * line is dropped -- a unit that cannot fault has no latch to report it in,
 * where the VM's print reports an OOM; reachable only when malloc fails on a
 * line over the 256-byte stack buffer). One fwrite per line is also what keeps
 * lines from concurrent cores whole (stdio locks each call), so
 * no print takes velo_lang_print_line_lock any more. */
static void
rd_emit_print_def(cg_t *cg, cx_node_t *seq, bool has_descs)
{
    bool fallible = cg->native_has_fallible;
    cx_push(cg, seq,
            cx_text(cg, cg->render_print_called ? "static void\n"
                                                : "static inline void\n"));
    rd_print_params(cg, seq);
    cx_push(cg, seq, cx_text(cg, "\n{\n    velo__render_env_t velo__env = {"));
    if (!rd_frame(cg, seq, RD_FRAME_ARG)) {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n"));
    if (cg->native_has_files) {
        /* A `file=` target not open for writing faults BEFORE the walk, the
         * VM's order (OP_PRINT checks writability first): a print
         * to stdin() never runs a user `__str__`, so the not-writable fault
         * wins over one the render would raise. velo_cg_put keeps the same
         * check as a backstop. A unit with files always has the latch. */
        cx_push(cg, seq,
                cx_text(cg, "    if (velo__pf != NULL && "
                            "!velo_lang_file_writable(velo__pf)) {\n"
                            "        velo_cgfault_kind(velo__err, "
                            "VELO_LANG_FAULT_FILE_PRINT_NOT_WRITABLE);\n"
                            "        return;\n"
                            "    }\n"));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "    velo_lang_render_ops_t velo__ops = "
                     "velo__render_ops;\n"
                     "    velo__ops.velo__ctx = &velo__env;\n"
                     "    char velo__stk[256];\n"
                     "    velo_lang_render_sink_t velo__sink;\n"
                     "    velo_lang_render_sink_init_stack(&velo__sink, "
                     "velo__stk, sizeof velo__stk);\n"
                     "    velo_lang_render_slots_sep(&velo__sink, &velo__ops, "
                     "%s, velo__ix, velo__slots, velo__n, velo__sep, "
                     "velo__end);\n",
                     has_descs ? "velo__render_descs" : "NULL"));
    if (fallible) {
        cx_push(cg, seq,
                cx_text(cg, "    if (velo__sink.velo__oom) {\n"
                            "        if (*velo__err == VELO_SUCCESS) {\n"
                            "            *velo__err = "
                            "VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        }\n"
                            "    } else if (*velo__err == VELO_SUCCESS) {\n"));
    } else {
        cx_push(cg, seq, cx_text(cg, "    if (!velo__sink.velo__oom) {\n"));
    }
    if (cg->native_has_pipe) {
        if (rd_print_takes_nopark(cg)) {
            /* A write the VM runs without parking: settled in place. */
            cx_push(cg, seq,
                    cx_text(cg, "        if (velo__nopark) {\n"
                                "            if (velo__pf != NULL) {\n"
                                "                velo_cg_put_nopark("
                                "velo__pf, velo__sink.velo__buf, "
                                "velo__sink.velo__len, velo__err);\n"
                                "            } else {\n"
                                "                velo_cg_print_nopark("
                                "velo__sink.velo__buf, "
                                "velo__sink.velo__len, velo__err);\n"
                                "            }\n"
                                "        } else "));
        } else {
            cx_push(cg, seq, cx_text(cg, "        "));
        }
        /* The site's drain settles what this leaves pending. */
        cx_push(cg, seq,
                cx_text(cg, "if (velo__pf != NULL) {\n"
                            "            velo_cg_put_park(velo__pf, "
                            "velo__sink.velo__buf, velo__sink.velo__len, "
                            "velo__err);\n"
                            "        } else {\n"
                            "            velo_cg_print_park("
                            "velo__sink.velo__buf, velo__sink.velo__len, "
                            "velo__err);\n"
                            "        }\n"));
    } else if (cg->native_has_files) {
        /* NULL = no `file=` (a stdout line). A `file=` site's File is never
         * NULL here: a faulted `file=` expression is stopped by the site's
         * statement fault guard before the call. */
        if (rd_print_takes_park(cg)) {
            /* A site's line stages; its drain writes it (the site's park). */
            cx_push(cg, seq,
                    cx_text(cg, "        if (velo__pf != NULL && velo__park) "
                                "{\n"
                                "            velo_cg_put_park(velo__pf, "
                                "velo__sink.velo__buf, velo__sink.velo__len, "
                                "velo__err);\n"
                                "        } else "));
        } else {
            cx_push(cg, seq, cx_text(cg, "        "));
        }
        cx_push(cg, seq,
                cx_text(cg, "if (velo__pf != NULL) {\n"
                            "            velo_cg_put(velo__pf, "
                            "velo__sink.velo__buf, velo__sink.velo__len, "
                            "velo__err);\n"
                            "        } else {\n"
                            "            velo_cg_print_put("
                            "velo__sink.velo__buf, velo__sink.velo__len, "
                            "velo__err);\n"
                            "        }\n"));
    } else if (fallible) {
        cx_push(cg, seq,
                cx_text(cg, "        velo_cg_print_put(velo__sink.velo__buf, "
                            "velo__sink.velo__len, velo__err);\n"));
    } else if (cg->lib_mode) {
        /* A library does not end its host's process. */
        cx_push(cg, seq,
                cx_text(cg, "        (void)velo_lang_print_put("
                            "velo__sink.velo__buf, velo__sink.velo__len);\n"));
    } else {
        /* A unit with no latch has no fault edge to end a task at. */
        cx_push(cg, seq,
                cx_text(cg, "        if (velo_lang_print_put("
                            "velo__sink.velo__buf, velo__sink.velo__len) == "
                            "VELO_STDIO_BROKEN) {\n"
                            "            velo_lang_print_broken_exit();\n"
                            "        }\n"));
    }
    cx_push(cg, seq,
            cx_text(cg, "    }\n"
                        "    velo_lang_render_sink_release(&velo__sink);\n"
                        "}\n\n"));
}

/* THE `str(container)` HELPER's definition: the text a print of the same
 * value writes (the walker, no separator, no newline) into a heap sink, copied
 * into a fresh arena str. A `__str__` that faults latches velo__err (the
 * statement's fault edge takes it from there) and the text is dropped; an
 * out-of-memory sink answers the out-of-memory str, as every native str
 * constructor does. */
static void
rd_emit_str_def(cg_t *cg, cx_node_t *seq, bool has_descs)
{
    cx_push(cg, seq,
            cx_text(cg, cg->render_str_called
                            ? "static velo_cgstr *\n"
                            : "static inline velo_cgstr *\n"));
    rd_str_params(cg, seq);
    cx_push(cg, seq, cx_text(cg, "\n{\n    velo__render_env_t velo__env = {"));
    if (!rd_frame(cg, seq, RD_FRAME_ARG)) {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "};\n"
                     "%s"
                     "    velo_lang_render_ops_t velo__ops = "
                     "velo__render_ops;\n"
                     "    velo__ops.velo__ctx = &velo__env;\n"
                     "    velo_lang_render_sink_t velo__sink;\n"
                     "    velo_lang_render_sink_init(&velo__sink, NULL, "
                     "NULL);\n"
                     "    velo_lang_render_slot(&velo__sink, &velo__ops, "
                     "%s, velo__slot, false);\n",
                     has_descs ? "" : "    (void)velo__ix;\n",
                     has_descs ? "velo__render_descs[velo__ix]" : "NULL"));
    if (cg->native_has_fallible) {
        cx_push(cg, seq,
                cx_text(cg, "    if (*velo__err != VELO_SUCCESS) {\n"
                            "        velo_lang_render_sink_free_heap("
                            "&velo__sink);\n"
                            "        return velo_cgstr_lit(velo__arena, \"\", "
                            "0);\n"
                            "    }\n"));
    }
    cx_push(cg, seq,
            cx_text(cg,
                    "    if (velo__sink.velo__oom) {\n"
                    "        velo_lang_render_sink_free_heap(&velo__sink);"
                    "\n"
                    "        return velo_cgstr_lit(velo__arena, \"\", 0);\n"
                    "    }\n"
                    "    char *velo__buf = velo_cgalloc(velo__arena, "
                    "velo__sink.velo__len + 1);\n"
                    "    if (velo__buf == NULL) {\n"
                    "        velo_lang_render_sink_free_heap(&velo__sink);"
                    "\n"
                    "        return velo_cgstr_lit(velo__arena, \"\", 0);\n"
                    "    }\n"
                    "    if (velo__sink.velo__len > 0) {\n"
                    "        memcpy(velo__buf, velo__sink.velo__buf, "
                    "velo__sink.velo__len);\n"
                    "    }\n"
                    "    velo__buf[velo__sink.velo__len] = '\\0';\n"
                    "    velo_cgstr *velo__r = velo_cgstr_wrap(velo__arena, "
                    "velo__buf, (int64_t)velo__sink.velo__len);\n"
                    "    velo_lang_render_sink_free_heap(&velo__sink);\n"
                    "    return velo__r;\n"
                    "}\n\n"));
}

/* main's ERROR-LINE helper's definition: binds main's
 * pool/latch fields into the environment record, renders the line through
 * render.h's velo_lang_render_main_error (the VM's lang_vm_render_main_error
 * makes the same call) into a HEAP sink, NUL-terminates it and hands the
 * buffer to the driver, which frees it after the arena is gone. A `__str__`
 * fault latched velo__err: the walker has already fallen back to the opaque
 * form, and the latch is CLEARED -- main has decided its outcome, and the
 * driver must report this line, not a runtime fault. NULL on OOM. */
static void
rd_emit_main_error_def(cg_t *cg, cx_node_t *seq)
{
    cx_push(cg, seq, cx_text(cg, "static char *\n"));
    rd_main_error_params(cg, seq);
    cx_push(cg, seq, cx_text(cg, "\n{\n    velo__render_env_t velo__env = {"));
    if (!rd_frame(cg, seq, RD_FRAME_ARG)) {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq,
            cx_text(cg, "};\n"
                        "    velo_lang_render_ops_t velo__ops = "
                        "velo__render_ops;\n"
                        "    velo__ops.velo__ctx = &velo__env;\n"
                        "    velo_lang_render_sink_t velo__sink;\n"
                        "    velo_lang_render_sink_init(&velo__sink, NULL, "
                        "NULL);\n"
                        "    velo_lang_render_main_error(&velo__sink, "
                        "&velo__ops, velo__render_descs[velo__ix], "
                        "velo__obj, velo__has_str, velo__text);\n"));
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, "    *velo__err = VELO_SUCCESS;\n"));
    }
    cx_push(cg, seq,
            cx_text(cg, "    velo_lang_sink_write(&velo__sink, \"\", 1);\n"
                        "    if (velo__sink.velo__oom) {\n"
                        "        velo_lang_render_sink_free_heap(&velo__sink);"
                        "\n"
                        "        return NULL;\n"
                        "    }\n"
                        "    return velo__sink.velo__buf;\n"
                        "}\n\n"));
}

void
emit_render_tables(cg_t *cg)
{
    if (cg->failed ||
        (cg->n_render_descs == 0 && !cg->render_print_declared &&
         !cg->render_main_error_declared && !cg->render_str_declared)) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* Render descriptors: one per "
                        "type a print renders,\n"
                        " * the __str__ / enum dispatcher and the container "
                        "body op behind a\n"
                        " * render ops record, and the print helper that walks "
                        "them\n"
                        " * (velo/lang/render.h). */\n"));
    for (const struct cg_render_desc *d = cg->render_descs; d != NULL;
         d = d->next) {
        cx_push(cg, seq, cx_text(cg, d->def));
    }
    bool has_descs = cg->n_render_descs > 0;
    if (has_descs) {
        cx_push(cg, seq,
                cx_text(cg, "static const velo_lang_render_desc_t *const "
                            "velo__render_descs[] = {"));
        for (uint32_t i = 0; i < cg->n_render_descs; i++) {
            cx_push(cg, seq,
                    cx_textf(cg, "%s&velo__rd%u", i > 0 ? ", " : "", i));
        }
        cx_push(cg, seq, cx_text(cg, "};\n\n"));
    }
    /* The dispatch environment: the frame arguments a native `__str__` takes
     * (a program-wide convention, so one record serves every print site). */
    bool fallible = cg->native_has_fallible;
    bool has_keys = cg->render_keys != NULL;
    cx_push(cg, seq, cx_text(cg, "typedef struct velo__render_env {\n"));
    if (!rd_frame(cg, seq, RD_FRAME_MEMBER)) {
        cx_push(cg, seq, cx_text(cg, "    int velo__none;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "} velo__render_env_t;\n\n"));
    bool str_struct = has_keys && rd_emit_dispatcher(cg, seq, true);
    bool str_enum = has_keys && rd_emit_dispatcher(cg, seq, false);
    if (fallible) {
        cx_push(cg, seq,
                cx_text(cg, "static bool\n"
                            "velo__render_faulted(const void *velo__ctx)\n"
                            "{\n"
                            "    return *((const velo__render_env_t "
                            "*)velo__ctx)->velo__err != VELO_SUCCESS;\n"
                            "}\n\n"));
    }
    /* obj_name stays NULL: a native cell names its variant through the
     * descriptor's tag table (rd_sum), never the object. */
    bool body_of = rd_emit_body_of(cg, seq);
    cx_push(cg, seq,
            cx_textf(cg,
                     "static const velo_lang_render_ops_t velo__render_ops = "
                     "{.velo__body_of = %s, .velo__str_struct = %s, "
                     ".velo__str_enum = %s, .velo__faulted = %s};\n\n",
                     body_of ? "velo__render_body_of" : "NULL",
                     str_struct ? "velo__render_str_struct" : "NULL",
                     str_enum ? "velo__render_str_enum" : "NULL",
                     fallible ? "velo__render_faulted" : "NULL"));
    if (cg->render_print_declared) {
        rd_emit_print_def(cg, seq, has_descs);
    }
    if (cg->render_main_error_declared && has_descs) {
        rd_emit_main_error_def(cg, seq);
    }
    if (cg->render_str_declared) {
        rd_emit_str_def(cg, seq, has_descs);
    }
    cx_write(cg, seq);
}
