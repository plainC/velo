/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_composite_keyed.c
 * @brief C backend: Set / Dict helpers for a COMPOSITE key (a tuple of keys,
 * an int-like `T | None`; docs/composite-keys-design.md).
 *
 * A Set / Dict over a composite key is CT_SET_STRUCT / CT_DICT_STRUCT, the
 * struct-keyed family's ctype: its helpers carry the SAME names (the infix is
 * the tuple's name, keyed_helper_infix) and the SAME parameter lists (the
 * pool prefix included, unused here), so every call site the struct family
 * has serves a composite key unchanged. The key parameter is the key's own C
 * type: a mixed tuple's or an optional's record BY VALUE, a uniform tuple's
 * `velo_list_i64 *`.
 * The keyed slot is a pointer to the record: a lookup probes the parameter's
 * address, an insert that misses stores a copy minted in the arena
 * (`<tuple>___I___new`, an optional's `___I___cell`; an optional's None is
 * the 0 slot); a uniform tuple is its own immutable record.
 *
 * Per key type `<T>___I___khash` / `___I___keq` walk the slot position by
 * position down to the shared leaf rules (velo_cgkeyed_int_hash,
 * velo_cgkeyed_str_hash / _eq), folded by velo_cgkeyed_combine as the VM's
 * composite rules do (dict.c).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_feature_internal.h" /* decl_has_feature_ctx */
#include "velo/lang/codegen_internal.h"         /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/type.h"

/* The most distinct composite key types (nested ones included) one program
 * may key by; past it the program declines. */
#define VELO_CG_MAX_COMPOSITE_KEYS 32

/* One composite key type the program keys by, and what it is used for. */
typedef struct {
    const struct velo_lang_type *t;
    char *name; /* keyed_composite_name, owned */
    bool set;   /* a Set element: the set family */
    bool dict;  /* a Dict key: the dict family */
    bool rules; /* khash / keq emitted */
} composite_key_t;

typedef struct {
    cg_t *cg;
    composite_key_t keys[VELO_CG_MAX_COMPOSITE_KEYS];
    int n;
    bool full;
} composite_collect_t;

/* @ref keyed_composite_name (codegen_types_internal.h). */
char *
keyed_composite_name(const cg_t *cg, const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    if (r != NULL && r->kind == VELO_LT_OPTIONAL) {
        /* a by-value `T | None`: its record's name (opt_cname_buf) */
        char buf[CG_CNAME_BUF_MAX];
        if (!opt_cname_buf(cg, r, buf, sizeof buf)) {
            return NULL;
        }
        size_t n = strlen(buf) + 1;
        char *out = malloc(n);
        if (out != NULL) {
            memcpy(out, buf, n);
        }
        return out;
    }
    char *name = tup_name_alloc(cg, t);
    static const char k_tup[] = "velo_cgtup";
    if (name == NULL || ctype_of_type(tsubst_resolve(t)) != CT_LIST_I64 ||
        strncmp(name, k_tup, sizeof k_tup - 1) != 0) {
        return name;
    }
    /* the uniform form: `velo_cgtupl<rest>` */
    size_t n = strlen(name);
    char *u = malloc(n + 2);
    if (u != NULL) {
        memcpy(u, k_tup, sizeof k_tup - 1);
        u[sizeof k_tup - 1] = 'l';
        memcpy(u + sizeof k_tup, name + sizeof k_tup - 1,
               n - (sizeof k_tup - 1) + 1);
    }
    free(name);
    return u;
}

/* Whether composite key @p t is a by-value record (a mixed tuple, an
 * optional): a probe passes its address, an insert that misses keeps a
 * minted copy. A uniform tuple is its own list. */
static bool
composite_by_value(const struct velo_lang_type *t)
{
    cg_ctype_t ct = ctype_of_type(tsubst_resolve(t));
    return ct == CT_TUPLE || ct == CT_OPTIONAL;
}

/* Whether composite key @p t is a by-value `T | None` (0 is its None). */
static bool
composite_is_optional(const struct velo_lang_type *t)
{
    return ctype_of_type(tsubst_resolve(t)) == CT_OPTIONAL;
}

/* Record @p t (used as a Set element when @p set, a Dict key when @p dict),
 * deduplicated by its C name. */
static void
composite_note(composite_collect_t *c, const struct velo_lang_type *t, bool set,
               bool dict)
{
    char *name = keyed_composite_name(c->cg, t);
    if (name == NULL) {
        c->full = true;
        return;
    }
    for (int i = 0; i < c->n; i++) {
        if (strcmp(c->keys[i].name, name) == 0) {
            c->keys[i].set = c->keys[i].set || set;
            c->keys[i].dict = c->keys[i].dict || dict;
            free(name);
            return;
        }
    }
    if (c->n == VELO_CG_MAX_COMPOSITE_KEYS) {
        c->full = true;
        free(name);
        return;
    }
    c->keys[c->n++] = (composite_key_t){t, name, set, dict, false};
}

static velo_ast_visit_t
composite_collect_visit(const velo_ast_node_t *n, void *ctx)
{
    composite_collect_t *c = ctx;
    if (n->rtype == NULL) {
        return VELO_AST_VISIT_DESCEND;
    }
    cg_ctype_t ct = ctype_of_type(n->rtype);
    const struct velo_lang_type *k =
        ct == CT_SET_STRUCT    ? tsubst_resolve(n->rtype->elem)
        : ct == CT_DICT_STRUCT ? tsubst_resolve(n->rtype->key)
                               : NULL;
    if (k != NULL && keyed_composite_type(k)) {
        composite_note(c, k, ct == CT_SET_STRUCT, ct == CT_DICT_STRUCT);
    }
    return c->full ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static bool
composite_collect_node(const velo_ast_node_t *n, const void *ctx)
{
    (void)velo_ast_visit(n, composite_collect_visit, (void *)ctx);
    return ((const composite_collect_t *)ctx)->full;
}

/* The C type of composite key @p t as a helper parameter: a mixed tuple's
 * or an optional's record by value, a uniform tuple's list pointer. */
static void
composite_key_ctype(const char *name, const struct velo_lang_type *t, char *buf,
                    size_t cap)
{
    if (composite_by_value(t)) {
        (void)snprintf(buf, cap, "%s ", name);
    } else {
        (void)snprintf(buf, cap, "velo_list_i64 *");
    }
}

/* @ref keyed_key_cdecl (codegen_types_internal.h). */
bool
keyed_key_cdecl(cg_t *cg, const struct velo_lang_type *kt, char *buf,
                size_t cap)
{
    if (!keyed_composite_type(kt)) {
        char sn[CG_CNAME_BUF_MAX];
        user_name_str(sn, sizeof sn, cg, cg->user_prefix,
                      kt != NULL ? kt->sdecl : NULL);
        int w = snprintf(buf, cap, "struct %s *", sn);
        return w > 0 && (size_t)w < cap;
    }
    char *name = keyed_composite_name(cg, kt);
    if (name == NULL) {
        return false;
    }
    composite_key_ctype(name, tsubst_resolve(kt), buf, cap);
    free(name);
    return true;
}

static void emit_composite_rules(cg_t *cg, composite_collect_t *c,
                                 const struct velo_lang_type *t);

/* The leaf expression folding position @p p, whose C value is @p e (an
 * lvalue for a mixed nested record), into a hash (@p eq false) or comparing
 * it with @p e2 (@p eq true). Nested composite rules are emitted first. */
static void
composite_leaf(cg_t *cg, composite_collect_t *c, const struct velo_lang_type *p,
               const char *e, const char *e2, bool eq, bool is_slot, char *out,
               size_t cap)
{
    p = tsubst_resolve(p);
    if (keyed_composite_type(p)) {
        emit_composite_rules(cg, c, p);
        char *pn = keyed_composite_name(cg, p);
        /* a mixed record held by value in its parent is addressed; in a
         * list slot, or as a uniform list, the slot is the pointer */
        const char *amp = !is_slot && composite_by_value(p) ? "&" : "";
        if (eq) {
            (void)snprintf(out, cap,
                           "%s" VELO_MANGLE_JOINT_INTERNAL
                           "keq((int64_t)(uintptr_t)%s(%s), "
                           "(int64_t)(uintptr_t)%s(%s))",
                           pn != NULL ? pn : "", amp, e, amp, e2);
        } else {
            (void)snprintf(out, cap,
                           "%s" VELO_MANGLE_JOINT_INTERNAL
                           "khash((int64_t)(uintptr_t)%s(%s))",
                           pn != NULL ? pn : "", amp, e);
        }
        free(pn);
        return;
    }
    if (p != NULL && (p->kind == VELO_LT_STRING || p->kind == VELO_LT_BYTES)) {
        if (eq) {
            (void)snprintf(out, cap,
                           "velo_cgkeyed_str_eq((int64_t)(uintptr_t)(%s), "
                           "(int64_t)(uintptr_t)(%s))",
                           e, e2);
        } else {
            (void)snprintf(
                out, cap, "velo_cgkeyed_str_hash((int64_t)(uintptr_t)(%s))", e);
        }
        return;
    }
    if (eq) {
        (void)snprintf(out, cap, "(int64_t)(%s) == (int64_t)(%s)", e, e2);
    } else {
        (void)snprintf(out, cap, "velo_cgkeyed_int_hash((int64_t)(%s))", e);
    }
}

/* Emit the keyed-ops callbacks of composite key @p name over its khash /
 * keq. */
static void
emit_composite_callbacks(cg_t *cg, const char *name)
{
    fprintf(cg->out,
            "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
            "khash_cb(void *velo__c, int64_t velo__s, int64_t *velo__out)\n{\n"
            "    (void)velo__c;\n"
            "    *velo__out = %s" VELO_MANGLE_JOINT_INTERNAL "khash(velo__s);\n"
            "    return true;\n}\n"
            "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
            "keq_cb(void *velo__c, int64_t velo__a, int64_t velo__b, bool "
            "*velo__out)\n{\n"
            "    (void)velo__c;\n"
            "    *velo__out = %s" VELO_MANGLE_JOINT_INTERNAL
            "keq(velo__a, velo__b);\n"
            "    return true;\n}\n\n",
            name, name, name, name);
}

/* The rules of `T | None` key @p name (an int-like payload): None (the 0
 * slot, or a record not present, as a tuple position holds it) hashes 0 and
 * equals only None; a present payload is an int key. */
static void
emit_composite_optional_rules(cg_t *cg, const char *name)
{
    fprintf(cg->out,
            "/* the composite key rules of %s "
            "(docs/composite-keys-design.md) */\n"
            "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
            "kpresent(int64_t velo__s)\n{\n"
            "    return velo__s != 0 && "
            "((const %s *)(uintptr_t)velo__s)->velo__present;\n}\n"
            "static inline int64_t\n%s" VELO_MANGLE_JOINT_INTERNAL
            "khash(int64_t velo__s)\n{\n"
            "    return !%s" VELO_MANGLE_JOINT_INTERNAL
            "kpresent(velo__s) ? 0 : velo_cgkeyed_int_hash((int64_t)"
            "((const %s *)(uintptr_t)velo__s)->velo__value);\n}\n"
            "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
            "keq(int64_t velo__a, int64_t velo__b)\n{\n"
            "    bool velo__pa = %s" VELO_MANGLE_JOINT_INTERNAL
            "kpresent(velo__a);\n"
            "    if (!velo__pa || !%s" VELO_MANGLE_JOINT_INTERNAL
            "kpresent(velo__b)) {\n"
            "        return velo__pa == %s" VELO_MANGLE_JOINT_INTERNAL
            "kpresent(velo__b);\n"
            "    }\n"
            "    return (int64_t)((const %s *)(uintptr_t)velo__a)"
            "->velo__value == (int64_t)((const %s *)(uintptr_t)velo__b)"
            "->velo__value;\n}\n",
            name, name, name, name, name, name, name, name, name, name, name,
            name);
    emit_composite_callbacks(cg, name);
}

/* Emit composite key @p t's khash / keq (and every nested key's first),
 * once per C name. */
static void
emit_composite_rules(cg_t *cg, composite_collect_t *c,
                     const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    composite_note(c, t, false, false);
    char *name = keyed_composite_name(cg, t);
    composite_key_t *k = NULL;
    for (int i = 0; i < c->n && name != NULL; i++) {
        if (strcmp(c->keys[i].name, name) == 0) {
            k = &c->keys[i];
        }
    }
    if (k == NULL || k->rules || c->full) {
        free(name);
        if (c->full) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "too many tuple key types to lower natively");
        }
        return;
    }
    k->rules = true;
    if (composite_is_optional(t)) {
        emit_composite_optional_rules(cg, name);
        free(name);
        return;
    }
    bool mixed = ctype_of_type(t) == CT_TUPLE;
    /* nested rules first, so the C sees them declared */
    char leaf[1024];
    for (uint32_t i = 0; i < t->nelems; i++) {
        composite_leaf(cg, c, t->elems[i], "0", "0", false, !mixed, leaf,
                       sizeof leaf);
    }
    fprintf(cg->out,
            "/* the composite key rules of %s (docs/composite-keys-design.md)"
            " */\n"
            "static inline int64_t\n%s" VELO_MANGLE_JOINT_INTERNAL
            "khash(int64_t velo__s)\n{\n"
            "    int64_t velo__h = VELO_CGKEYED_COMPOSITE_SEED;\n",
            name, name);
    if (mixed) {
        fprintf(cg->out,
                "    const %s *velo__r = (const %s *)(uintptr_t)"
                "velo__s;\n",
                name, name);
        for (uint32_t i = 0; i < t->nelems; i++) {
            char e[48];
            (void)snprintf(e, sizeof e, "velo__r->velo__p%u", (unsigned)i);
            composite_leaf(cg, c, t->elems[i], e, NULL, false, false, leaf,
                           sizeof leaf);
            fprintf(cg->out,
                    "    velo__h = velo_cgkeyed_combine(velo__h, %s);\n", leaf);
        }
    } else {
        composite_leaf(cg, c, t->elem, "velo__l->velo__items[velo__k]", NULL,
                       false, true, leaf, sizeof leaf);
        fprintf(cg->out,
                "    const velo_list_i64 *velo__l = (const velo_list_i64 *)"
                "(uintptr_t)velo__s;\n"
                "    for (int64_t velo__k = 0; velo__k < velo__l->velo__len; "
                "velo__k++) {\n"
                "        velo__h = velo_cgkeyed_combine(velo__h, %s);\n"
                "    }\n",
                leaf);
    }
    fprintf(cg->out,
            "    return velo_cgkeyed_int_hash(velo__h);\n}\n"
            "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
            "keq(int64_t velo__a, int64_t velo__b)\n{\n",
            name);
    if (mixed) {
        fprintf(cg->out,
                "    const %s *velo__ra = (const %s *)(uintptr_t)velo__a;\n"
                "    const %s *velo__rb = (const %s *)(uintptr_t)velo__b;\n"
                "    return true",
                name, name, name, name);
        for (uint32_t i = 0; i < t->nelems; i++) {
            char ea[48];
            char eb[48];
            (void)snprintf(ea, sizeof ea, "velo__ra->velo__p%u", (unsigned)i);
            (void)snprintf(eb, sizeof eb, "velo__rb->velo__p%u", (unsigned)i);
            composite_leaf(cg, c, t->elems[i], ea, eb, true, false, leaf,
                           sizeof leaf);
            fprintf(cg->out, " &&\n           %s", leaf);
        }
        fputs(";\n}\n", cg->out);
    } else {
        composite_leaf(cg, c, t->elem, "velo__la->velo__items[velo__k]",
                       "velo__lb->velo__items[velo__k]", true, true, leaf,
                       sizeof leaf);
        fprintf(cg->out,
                "    const velo_list_i64 *velo__la = (const velo_list_i64 *)"
                "(uintptr_t)velo__a;\n"
                "    const velo_list_i64 *velo__lb = (const velo_list_i64 *)"
                "(uintptr_t)velo__b;\n"
                "    if (velo__la->velo__len != velo__lb->velo__len) {\n"
                "        return false;\n"
                "    }\n"
                "    for (int64_t velo__k = 0; velo__k < velo__la->velo__len; "
                "velo__k++) {\n"
                "        if (!(%s)) {\n"
                "            return false;\n"
                "        }\n"
                "    }\n"
                "    return true;\n}\n",
                leaf);
    }
    emit_composite_callbacks(cg, name);
    free(name);
}

/* The ops record every helper of composite key @p name opens with. */
static void
composite_ops_open(cg_t *cg, const char *name)
{
    fprintf(cg->out,
            "    velo_cgkeyed_ops velo__o = {%s" VELO_MANGLE_JOINT_INTERNAL
            "khash_cb, %s" VELO_MANGLE_JOINT_INTERNAL "keq_cb, (void *)0};\n",
            name, name);
}

/* The slot of key parameter `velo__v` (a probe's query), and the minted
 * slot an insert that missed keeps instead (the same pointer for a uniform
 * tuple, already an immutable record; 0 for an optional's None). */
static void
composite_slots(const char *name, const struct velo_lang_type *t, char *q,
                size_t qcap, char *mint, size_t mcap)
{
    bool mixed = composite_by_value(t);
    if (composite_is_optional(t)) {
        (void)snprintf(q, qcap,
                       "(velo__v.velo__present ? (int64_t)(uintptr_t)&velo__v "
                       ": 0)");
        (void)snprintf(
            mint, mcap,
            "%s" VELO_MANGLE_JOINT_INTERNAL "cell(velo__arena, velo__v)", name);
        return;
    }
    (void)snprintf(q, qcap, "(int64_t)(uintptr_t)%svelo__v", mixed ? "&" : "");
    if (mixed) {
        (void)snprintf(mint, mcap,
                       "(int64_t)(uintptr_t)%s" VELO_MANGLE_JOINT_INTERNAL
                       "new(velo__arena, velo__v)",
                       name);
    } else {
        (void)snprintf(mint, mcap, "(int64_t)(uintptr_t)velo__v");
    }
}

/* After an insert of query slot `velo__q` into keyed column @p items of
 * length @p len: a fresh append holds the query's address, which is
 * replaced by the minted record (a hit kept the stored one). */
static void
composite_mint_fix(cg_t *cg, bool mixed, const char *items, const char *len,
                   const char *mint)
{
    if (!mixed) {
        return;
    }
    fprintf(cg->out,
            "    if (%s > 0 && %s[%s - 1] == velo__q) {\n"
            "        %s[%s - 1] = %s;\n"
            "    }\n",
            len, items, len, items, len, mint);
}

/* The Set[<T>] family: the struct family's names and parameter lists
 * (emit_native_struct_set_helpers). */
static void
emit_composite_set_helpers(cg_t *cg, const composite_key_t *k,
                           const char *xparams, const char *xargs)
{
    const char *n = k->name;
    bool mixed = composite_by_value(k->t);
    char kc[CG_CNAME_BUF_MAX + 4];
    composite_key_ctype(n, k->t, kc, sizeof kc);
    char q[160];
    char mint[CG_CNAME_BUF_MAX + 80];
    composite_slots(n, k->t, q, sizeof q, mint, sizeof mint);
    const char *jn = VELO_MANGLE_JOINT_INTERNAL;
    fprintf(cg->out,
            "static inline bool velo_cgset_%s%scontains(velo_list_i64 "
            "*velo__s, %svelo__v, velo_arena_t *velo__arena, "
            "%svelo_error_code_t *velo__err) {\n    (void)velo__arena;\n",
            n, jn, kc, xparams);
    composite_ops_open(cg, n);
    fprintf(cg->out,
            "    return velo_cgkeyed_set_contains(velo__s, %s, &velo__o, "
            "velo__err);\n}\n",
            q);
    fprintf(cg->out,
            "static inline void velo_cgset_%s%sadd(velo_arena_t *velo__arena, "
            "%svelo_error_code_t *velo__err, velo_list_i64 *velo__s, "
            "%svelo__v) {\n",
            n, jn, xparams, kc);
    composite_ops_open(cg, n);
    fprintf(cg->out,
            "    int64_t velo__q = %s;\n"
            "    velo_cgkeyed_set_add(velo__arena, velo__s, velo__q, "
            "&velo__o, velo__err);\n",
            q);
    composite_mint_fix(cg, mixed, "velo__s->velo__items", "velo__s->velo__len",
                       mint);
    fputs("}\n", cg->out);
    fprintf(cg->out,
            "static inline velo_list_i64 *velo_cgset_%s%snew(velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err, %s*velo__src, "
            "int64_t velo__n) {\n"
            "    velo_list_i64 *velo__s = velo_cglist_i64_new(velo__arena, "
            "(const int64_t *)0, 0);\n"
            "    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++)\n"
            "        velo_cgset_%s%sadd(velo__arena, %svelo__err, velo__s, "
            "velo__src[velo__k]);\n"
            "    return velo__s;\n}\n",
            n, jn, xparams, kc, n, jn, xargs);
    /* a List element of the key's type: its slot read back (an optional's
     * 0 is None, a mixed tuple's slot its minted record) */
    char elem[CG_CNAME_BUF_MAX + 96];
    if (composite_is_optional(k->t)) {
        (void)snprintf(elem, sizeof elem,
                       "%s" VELO_MANGLE_JOINT_INTERNAL "slot_get(", n);
    } else {
        (void)snprintf(elem, sizeof elem, "%s(%s%s)(uintptr_t)(",
                       mixed ? "*" : "", kc, mixed ? "*" : "");
    }
    fprintf(cg->out,
            "static inline velo_list_i64 *velo_cgset_%s%sfrom_list("
            "velo_arena_t *velo__arena, %svelo_error_code_t *velo__err, "
            "const velo_list_i64 *velo__src) {\n"
            "    velo_list_i64 *velo__s = velo_cglist_i64_new(velo__arena, "
            "(const int64_t *)0, 0);\n"
            "    if (velo__src == NULL)\n"
            "        return velo__s;\n"
            "    for (int64_t velo__k = 0; velo__k < velo__src->velo__len; "
            "velo__k++)\n"
            "        velo_cgset_%s%sadd(velo__arena, %svelo__err, velo__s, "
            "%svelo__src->velo__items[velo__k]));\n"
            "    return velo__s;\n}\n",
            n, jn, xparams, n, jn, xargs, elem);
    static const char *const removers[2] = {"remove", "discard"};
    for (int r = 0; r < 2; r++) {
        fprintf(cg->out,
                "static inline %s velo_cgset_%s%s%s(velo_list_i64 *velo__s, "
                "%svelo__v, velo_arena_t *velo__arena, %svelo_error_code_t "
                "*velo__err) {\n    (void)velo__arena;\n",
                r == 0 ? "bool" : "void", n, jn, removers[r], kc, xparams);
        composite_ops_open(cg, n);
        fprintf(cg->out,
                "    %svelo_cgkeyed_set_%s(velo__s, %s, &velo__o, "
                "velo__err);\n}\n",
                r == 0 ? "return " : "", removers[r], q);
    }
    fprintf(cg->out,
            "static inline bool velo_cgset_%s%seq(velo_list_i64 *velo__a, "
            "velo_list_i64 *velo__b, velo_arena_t *velo__arena, "
            "%svelo_error_code_t *velo__err) {\n    (void)velo__arena;\n",
            n, jn, xparams);
    composite_ops_open(cg, n);
    fputs("    return velo_cgkeyed_set_eq(velo__a, velo__b, &velo__o, "
          "velo__err);\n}\n",
          cg->out);
    fprintf(cg->out,
            "static inline velo_list_i64 *velo_cgset_%s%sbulk(velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err, "
            "velo_cgkeyed_bulk_form velo__form, int velo__op, velo_list_i64 "
            "*velo__a, const velo_list_i64 *velo__b, bool velo__b_list) {\n",
            n, jn, xparams);
    composite_ops_open(cg, n);
    fputs("    return velo_cgset_bulk(velo__arena, velo__form, velo__op, "
          "velo__a, velo__b, velo__b_list, &velo__o, velo__err);\n}\n",
          cg->out);
    fprintf(cg->out,
            "static inline bool velo_cgset_%s%sbulk_is(velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err, int velo__op, "
            "velo_list_i64 *velo__a, const velo_list_i64 *velo__b, bool "
            "velo__b_list) {\n",
            n, jn, xparams);
    composite_ops_open(cg, n);
    fputs("    return velo_cgset_bulk_is(velo__arena, velo__op, velo__a, "
          "velo__b, velo__b_list, &velo__o, velo__err);\n}\n\n",
          cg->out);
}

/* The Dict[<T>, V] family: the struct family's names and parameter lists
 * (emit_native_struct_dict_helpers). */
static void
emit_composite_dict_helpers(cg_t *cg, const composite_key_t *k,
                            const char *xparams, const char *xargs)
{
    const char *n = k->name;
    bool mixed = composite_by_value(k->t);
    char kc[CG_CNAME_BUF_MAX + 4];
    composite_key_ctype(n, k->t, kc, sizeof kc);
    char q[160];
    char mint[CG_CNAME_BUF_MAX + 80];
    composite_slots(n, k->t, q, sizeof q, mint, sizeof mint);
    const char *jn = VELO_MANGLE_JOINT_INTERNAL;
    /* the lookups: (d, k, [extra,] arena, pools, err) */
    static const struct {
        const char *op;
        const char *ret;
        const char *extra_params;
        const char *body;
    } finds[] = {
        {"find", "int64_t", "",
         "    return velo_cgkeyed_dict_find(velo__d, %s, &velo__o, "
         "velo__err);\n"},
        {"get", "int64_t", "",
         "    return velo_cgkeyed_dict_get(velo__d, %s, &velo__o, "
         "velo__err);\n"},
        {"del", "void", "",
         "    velo_cgkeyed_dict_del(velo__d, %s, &velo__o, velo__err);\n"},
        {"get_or", "int64_t", "int64_t velo__dflt, ",
         "    return velo_cgkeyed_dict_get_or(velo__d, %s, velo__dflt, "
         "&velo__o, velo__err);\n"},
        {"get_ptr", "const int64_t *", "",
         "    int64_t velo__at = velo_cgkeyed_dict_find(velo__d, %s, "
         "&velo__o, velo__err);\n"
         "    return velo__at < 0 ? NULL : "
         "&velo__d->velo__values[velo__at];\n"},
        {"pop", "int64_t", "int64_t velo__dflt, int velo__has_dflt, ",
         "    return velo_cgkeyed_dict_pop(velo__d, %s, velo__dflt, "
         "velo__has_dflt, &velo__o, velo__err);\n"},
    };
    for (size_t i = 0; i < sizeof finds / sizeof finds[0]; i++) {
        fprintf(cg->out,
                "static inline %s velo_cgdict_%s%s%s(velo_cgdict_ii *velo__d, "
                "%svelo__v, %svelo_arena_t *velo__arena, %svelo_error_code_t "
                "*velo__err) {\n    (void)velo__arena;\n",
                finds[i].ret, n, jn, finds[i].op, kc, finds[i].extra_params,
                xparams);
        composite_ops_open(cg, n);
        fprintf(cg->out, finds[i].body, q);
        fputs("}\n", cg->out);
    }
    /* set: (arena, pools, err, d, k, v) */
    fprintf(cg->out,
            "static inline void velo_cgdict_%s%sset(velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err, velo_cgdict_ii "
            "*velo__d, %svelo__v, int64_t velo__val) {\n",
            n, jn, xparams, kc);
    composite_ops_open(cg, n);
    fprintf(cg->out,
            "    int64_t velo__q = %s;\n"
            "    velo_cgkeyed_dict_set(velo__arena, velo__d, velo__q, "
            "velo__val, &velo__o, velo__err);\n",
            q);
    composite_mint_fix(cg, mixed, "velo__d->velo__keys", "velo__d->velo__len",
                       mint);
    fputs("}\n", cg->out);
    fprintf(cg->out,
            "static inline int64_t velo_cgdict_%s%ssetdefault(velo_cgdict_ii "
            "*velo__d, %svelo__v, int64_t velo__val, velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err) {\n",
            n, jn, kc, xparams);
    composite_ops_open(cg, n);
    fprintf(cg->out,
            "    int64_t velo__at = velo_cgkeyed_dict_find(velo__d, %s, "
            "&velo__o, velo__err);\n"
            "    if (velo__at >= 0) {\n"
            "        return velo__d->velo__values[velo__at];\n"
            "    }\n"
            "    if (*velo__err == VELO_SUCCESS) {\n"
            "        velo_cgdict_%s%sset(velo__arena, %svelo__err, velo__d, "
            "velo__v, velo__val);\n"
            "    }\n"
            "    return velo__val;\n}\n",
            q, n, jn, xargs);
    fprintf(cg->out,
            "static inline velo_cgdict_ii *velo_cgdict_%s%snew(velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err, %s*velo__keys, "
            "const int64_t *velo__vals, int64_t velo__n) {\n"
            "    velo_cgdict_ii *velo__d = velo_cgdict_ii_new(velo__arena, "
            "(const int64_t *)0, (const int64_t *)0, 0);\n"
            "    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++)\n"
            "        velo_cgdict_%s%sset(velo__arena, %svelo__err, velo__d, "
            "velo__keys[velo__i], velo__vals[velo__i]);\n"
            "    return velo__d;\n}\n",
            n, jn, xparams, kc, n, jn, xargs);
    fprintf(cg->out,
            "static inline bool velo_cgdict_%s%seq(velo_cgdict_ii *velo__a, "
            "velo_cgdict_ii *velo__b, int velo__vmode, velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err) {\n"
            "    (void)velo__arena;\n",
            n, jn, xparams);
    composite_ops_open(cg, n);
    fputs("    return velo_cgkeyed_dict_eq(velo__a, velo__b, &velo__o, "
          "velo__vmode, velo__err);\n}\n",
          cg->out);
    fprintf(cg->out,
            "static inline velo_cgdict_ii *velo_cgdict_%s%sbulk(velo_arena_t "
            "*velo__arena, %svelo_error_code_t *velo__err, "
            "velo_cgkeyed_bulk_form velo__form, velo_cgdict_ii *velo__d, "
            "const velo_cgdict_ii *velo__src, const velo_list_i64 "
            "*velo__pairs, velo_cgdict_pair_fn velo__pair) {\n",
            n, jn, xparams);
    composite_ops_open(cg, n);
    fputs("    return velo_cgdict_ii_bulk(velo__arena, velo__form, velo__d, "
          "velo__src, velo__pairs, velo__pair, &velo__o, velo__err);\n}\n\n",
          cg->out);
}

/* @ref program_keys_composite (codegen_stmt_internal.h). */
bool
program_keys_composite(cg_t *cg)
{
    composite_collect_t c = {.cg = cg};
    tsubst_saved_t saved = tsubst_bind(NULL, 0);
    for (size_t i = 0; i < cg->prog->items.count && c.n == 0 && !c.full; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
            d->kind == VELO_AST_ENUM_DECL) {
            (void)decl_has_feature_ctx(d, composite_collect_node, &c);
        }
    }
    tsubst_restore(saved);
    bool any = c.n > 0 || c.full;
    for (int i = 0; i < c.n; i++) {
        free(c.keys[i].name);
    }
    return any;
}

/* @ref emit_native_composite_keyed_helpers (codegen_stmt_internal.h). */
void
emit_native_composite_keyed_helpers(cg_t *cg)
{
    composite_collect_t c = {.cg = cg};
    tsubst_saved_t saved = tsubst_bind(NULL, 0);
    for (size_t i = 0; i < cg->prog->items.count && !c.full; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL || d->kind == VELO_AST_STRUCT_DECL ||
            d->kind == VELO_AST_ENUM_DECL) {
            (void)decl_has_feature_ctx(d, composite_collect_node, &c);
        }
    }
    if (c.full) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "too many tuple key types to lower natively");
    }
    int used = c.n; /* the keyed uses; nested rules append past it */
    for (int i = 0; i < used && !cg->failed; i++) {
        emit_composite_rules(cg, &c, c.keys[i].t);
    }
    char xtypes[160];
    char xparams[224];
    char xargs[96];
    pool_prefix_strings(cg, xtypes, sizeof xtypes, xparams, sizeof xparams,
                        xargs, sizeof xargs);
    for (int i = 0; i < used && !cg->failed; i++) {
        if (c.keys[i].set) {
            emit_composite_set_helpers(cg, &c.keys[i], xparams, xargs);
        }
        if (c.keys[i].dict) {
            emit_composite_dict_helpers(cg, &c.keys[i], xparams, xargs);
        }
    }
    tsubst_restore(saved);
    for (int i = 0; i < c.n; i++) {
        free(c.keys[i].name);
    }
}
