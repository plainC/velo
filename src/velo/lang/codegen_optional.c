/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* `T | None` in the C backend (docs/optional-design.md DEC-OPT-4 (b)): the
 * per-payload by-value record family velo_cgopt_<token>
 * { bool velo__present; <T> velo__value; } (CT_OPTIONAL), named from the
 * shared ctype token table (ct_token_buf) and emitted once per program from
 * a usage scan, beside its `___I___eq` helper. Present first, so the zero
 * record is None. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* the internal joint of the eq helper */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* The most distinct optional families one program lowers; past it the
 * program declines (the tuple registry's bound). */
#define VELO_CG_MAX_OPT_FAMILIES 16

bool
opt_cname_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
              size_t cap)
{
    t = tsubst_resolve(t);
    if (t != NULL && t->kind == VELO_LT_OPTIONAL &&
        tsubst_resolve(t->elem) != NULL &&
        tsubst_resolve(t->elem)->kind == VELO_LT_OPTIONAL) {
        t = tsubst_resolve(t->elem); /* a generic `T | None` at an optional T */
    }
    char tok[160];
    if (t == NULL || t->kind != VELO_LT_OPTIONAL ||
        ctype_of_type(t) != CT_OPTIONAL ||
        !ct_token_buf(cg, t->elem, tok, sizeof tok)) {
        return false;
    }
    int n = snprintf(buf, cap, "velo_cgopt_%s", tok);
    return n > 0 && (size_t)n < cap;
}

void
emit_opt_cname(cg_t *cg, const struct velo_lang_type *t)
{
    char buf[VELO_CG_OPT_NAME_BUF];
    if (!opt_cname_buf(cg, t, buf, sizeof buf)) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "an optional could not be named natively");
        return;
    }
    fputs(buf, cg->out);
}

typedef struct {
    cg_t *cg;
    const struct velo_lang_type *seen[VELO_CG_MAX_OPT_FAMILIES];
    char names[VELO_CG_MAX_OPT_FAMILIES][192];
    int nseen;
    bool overflow;
} opt_scan_t;

/* Record optional type @p t's family once, by its C NAME (two payloads
 * one C type spells -- int and char -- are one typedef). */
static void
opt_scan_type(opt_scan_t *s, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t != NULL && t->kind == VELO_LT_ERRUNION) {
        t = tsubst_resolve(t->elem); /* an error union's ok half */
    }
    char buf[192];
    if (t == NULL || t->kind != VELO_LT_OPTIONAL ||
        !opt_cname_buf(s->cg, t, buf, sizeof buf)) {
        return;
    }
    for (int k = 0; k < s->nseen; k++) {
        if (strcmp(s->names[k], buf) == 0) {
            return;
        }
    }
    if (s->nseen == VELO_CG_MAX_OPT_FAMILIES) {
        s->overflow = true;
        return;
    }
    memcpy(s->names[s->nseen], buf, sizeof buf);
    s->seen[s->nseen++] = t;
}

/* opt_scan_type over @p t and every container element, dict value and
 * tuple position below it (`List[int | None]` needs its family even where
 * no element is read). A struct's fields are scanned at their own nodes,
 * so the walk follows the type's own (finite) nesting only. */
static void
opt_scan_deep(opt_scan_t *s, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return;
    }
    opt_scan_type(s, t);
    switch (t->kind) {
    case VELO_LT_LIST:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_CHAN:
    case VELO_LT_ERRUNION:
    case VELO_LT_FUTURE:
        opt_scan_deep(s, t->elem);
        break;
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
            opt_scan_deep(s, t->elems[i]);
        }
        opt_scan_deep(s, t->elem);
        break;
    default:
        break;
    }
}

bool
type_holds_optional_record(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL) {
        return false;
    }
    if (ctype_of_type(t) == CT_OPTIONAL) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_LIST:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_CHAN:
    case VELO_LT_ERRUNION:
    case VELO_LT_FUTURE:
        return type_holds_optional_record(t->elem);
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
            if (type_holds_optional_record(t->elems[i])) {
                return true;
            }
        }
        return type_holds_optional_record(t->elem);
    default:
        return false;
    }
}

static velo_ast_visit_t
opt_scan_visit(const velo_ast_node_t *n, void *ctx)
{
    opt_scan_deep((opt_scan_t *)ctx, n->rtype);
    return VELO_AST_VISIT_DESCEND;
}

void
emit_native_optional_typedefs(cg_t *cg)
{
    opt_scan_t s = {.cg = cg};
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        (void)velo_ast_visit(d, opt_scan_visit, &s);
        if (d->kind == VELO_AST_TASK_DECL) {
            opt_scan_deep(&s, task_ret_type(d));
        }
    }
    if (s.overflow) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "too many distinct optional types");
        return;
    }
    if (s.nseen > 0) {
        /* `d.get(k)`'s slot lookup for the str- and int-keyed dicts (a
         * struct-keyed dict's is its own `___I___get_ptr`). */
        fputs("static inline const int64_t *\n"
              "velo_cgdict_si" VELO_MANGLE_JOINT_INTERNAL
              "get_ptr(velo_cgdict *velo__d, velo_cgstr *velo__k)\n{\n"
              "    int64_t velo__at = velo_cgdict_find(velo__d, velo__k);\n"
              "    return velo__at < 0 ? NULL : "
              "&velo__d->velo__values[velo__at];\n"
              "}\n\n"
              "static inline const int64_t *\n"
              "velo_cgdict_ii" VELO_MANGLE_JOINT_INTERNAL
              "get_ptr(velo_cgdict_ii *velo__d, int64_t velo__k)\n{\n"
              "    int64_t velo__at = velo_cgdict_ii_find(velo__d, velo__k);\n"
              "    return velo__at < 0 ? NULL : "
              "&velo__d->velo__values[velo__at];\n"
              "}\n\n",
              cg->out);
    }
    for (int k = 0; k < s.nseen && !cg->failed; k++) {
        const struct velo_lang_type *t = s.seen[k];
        const struct velo_lang_type *pt = tsubst_resolve(t->elem);
        if (pt != NULL && pt->kind == VELO_LT_OPTIONAL) {
            pt = tsubst_resolve(pt->elem); /* flattened, as opt_cname_buf */
        }
        const char *name = s.names[k];
        fputs("typedef struct {\n    bool velo__present;\n    ", cg->out);
        emit_native_type(cg, 0, ctype_of_type(pt),
                         pt != NULL ? pt->sdecl : NULL, pt);
        fprintf(cg->out, "velo__value;\n} %s;\n\n", name);
        /* Equal when both are absent, or both present with equal payloads
         * (a float keeps IEEE `==`: NaN is unequal to itself). */
        fprintf(cg->out,
                "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
                "eq(%s velo__a, %s velo__b)\n{\n"
                "    return velo__a.velo__present == velo__b.velo__present &&\n"
                "           (!velo__a.velo__present ||\n"
                "            velo__a.velo__value == velo__b.velo__value);\n"
                "}\n\n",
                name, name, name);
        /* A container slot (DEC-OPT-4 (c)): a present value rides an
         * arena-minted copy, an absent one the 0 slot, which every read
         * (an OOM-latched mint, a faulted get) also takes as None. */
        fprintf(cg->out,
                "static inline int64_t\n%s" VELO_MANGLE_JOINT_INTERNAL
                "cell(velo_arena_t *velo__arena, %s velo__v)\n{\n"
                "    if (!velo__v.velo__present) {\n"
                "        return 0;\n"
                "    }\n"
                "    %s *velo__c = velo_cgalloc(velo__arena, sizeof "
                "*velo__c);\n"
                "    if (velo__c != NULL) {\n"
                "        *velo__c = velo__v;\n"
                "    }\n"
                "    return (int64_t)(intptr_t)velo__c;\n"
                "}\n\n"
                "static inline %s\n%s" VELO_MANGLE_JOINT_INTERNAL
                "slot_get(int64_t velo__s)\n{\n"
                "    if (velo__s == 0) {\n"
                "        return (%s){0};\n"
                "    }\n"
                "    return *(%s *)(intptr_t)velo__s;\n"
                "}\n\n",
                name, name, name, name, name, name, name);
        /* `==` on a List / str-keyed Dict / int-keyed Dict of this
         * optional: element-wise through the family's `___I___eq`. */
        static const struct {
            const char *suffix;
            const char *ctype;
            const char *find; /* NULL for a List: by position */
        } k_containers[] = {
            {"list_eq", "velo_list_i64", NULL},
            {"dict_eq", "velo_cgdict",
             "velo_cgdict_find(velo__b, (velo_cgstr *)velo__a->velo__keys"
             "[velo__k])"},
            {"dict_ii_eq", "velo_cgdict_ii",
             "velo_cgdict_ii_find(velo__b, velo__a->velo__keys[velo__k])"},
        };
        for (size_t c = 0; c < sizeof k_containers / sizeof k_containers[0];
             c++) {
            bool list = k_containers[c].find == NULL;
            fprintf(cg->out,
                    "static inline bool\n%s" VELO_MANGLE_JOINT_INTERNAL
                    "%s(%s *velo__a, %s *velo__b)\n{\n"
                    "    if (velo__a->velo__len != velo__b->velo__len) {\n"
                    "        return false;\n"
                    "    }\n"
                    "    for (int64_t velo__k = 0; velo__k < "
                    "velo__a->velo__len; velo__k++) {\n",
                    name, k_containers[c].suffix, k_containers[c].ctype,
                    k_containers[c].ctype);
            if (!list) {
                fprintf(cg->out, "        int64_t velo__at = %s;\n",
                        k_containers[c].find);
            }
            fprintf(
                cg->out,
                "        if (%s!%s" VELO_MANGLE_JOINT_INTERNAL
                "eq(%s" VELO_MANGLE_JOINT_INTERNAL
                "slot_get(velo__a->%s[velo__k]), %s" VELO_MANGLE_JOINT_INTERNAL
                "slot_get(velo__b->%s[%s]))) {\n"
                "            return false;\n"
                "        }\n"
                "    }\n"
                "    return true;\n"
                "}\n\n",
                list ? "" : "velo__at < 0 || ", name, name,
                list ? "velo__items" : "velo__values", name,
                list ? "velo__items" : "velo__values",
                list ? "velo__k" : "velo__at");
        }
        /* `d.get(k)` over a by-value V: the value slot get_ptr found
         * (NULL on a miss) as the optional. */
        fprintf(cg->out,
                "static inline %s\n%s" VELO_MANGLE_JOINT_INTERNAL
                "from_ptr(const int64_t *velo__p)\n{\n"
                "    if (velo__p == NULL) {\n"
                "        return (%s){0};\n"
                "    }\n"
                "    return (%s){true, %s(*velo__p)};\n"
                "}\n\n",
                name, name, name, name,
                pt != NULL && pt->kind == VELO_LT_FLOAT ? "velo_cg_slot_to_f64"
                                                        : "");
        /* str(): the payload's text through @p velo__conv (the call site's
         * opt_str_converter: int and char share this record), or `None`. */
        fprintf(cg->out,
                "static inline velo_cgstr *\n%s" VELO_MANGLE_JOINT_INTERNAL
                "str(velo_arena_t *velo__arena, %s velo__o,\n"
                "    velo_cgstr *(*velo__conv)(velo_arena_t *, ",
                name, name);
        emit_native_type(cg, 0, ctype_of_type(pt),
                         pt != NULL ? pt->sdecl : NULL, pt);
        fputs("))\n{\n"
              "    return velo__o.velo__present\n"
              "               ? velo__conv(velo__arena, velo__o.velo__value)\n"
              "               : velo_cgstr_lit(velo__arena, \"None\", 4);\n"
              "}\n\n",
              cg->out);
    }
}

const char *
opt_str_converter(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    const struct velo_lang_type *pt = t != NULL && t->kind == VELO_LT_OPTIONAL
                                          ? tsubst_resolve(t->elem)
                                          : NULL;
    switch (pt != NULL ? pt->kind : VELO_LT_ANY) {
    case VELO_LT_INT:
        return "velo_cgstr_from_i64";
    case VELO_LT_FLOAT:
        return "velo_cgstr_from_f64";
    case VELO_LT_BOOL:
        return "velo_cgstr_from_bool";
    case VELO_LT_CHAR:
        return "velo_cgstr_from_char";
    default:
        return NULL;
    }
}

bool
node_is_nullable(const velo_ast_node_t *n)
{
    const struct velo_lang_type *t =
        n != NULL ? tsubst_resolve(n->rtype) : NULL;
    return t != NULL && t->nullable;
}

bool
binary_is_optional_eq(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_BINARY &&
           (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
           (ctype_of(n->a) == CT_OPTIONAL || ctype_of(n->b) == CT_OPTIONAL ||
            node_is_nullable(n->a) || node_is_nullable(n->b));
}

bool
cg_match_opt_subject(const velo_ast_node_t *subj,
                     const struct velo_lang_type **payload, cg_ctype_t *pct)
{
    const struct velo_lang_type *t =
        subj != NULL ? tsubst_resolve(subj->rtype) : NULL;
    if (t == NULL) {
        return false;
    }
    if (t->kind == VELO_LT_OPTIONAL) {
        *payload = tsubst_resolve(t->elem);
        *pct = ctype_of_type(*payload);
        return *payload != NULL;
    }
    if (t->nullable) {
        *payload = t; /* the payload's own C type, NULL being None */
        *pct = ctype_of(subj);
        return true;
    }
    return false;
}

bool
cg_opt_arm_takes_whole(const velo_ast_node_t *pat)
{
    return !velo_ast_pattern_is_none(pat) && !velo_ast_pattern_unwraps(pat);
}

bool
cg_match_whole_capture(const velo_ast_node_t *pat, cg_ctype_t st)
{
    return pat != NULL && pat->kind == VELO_AST_PATTERN &&
           pat->aux == VELO_AST_PAT_CAPTURE &&
           (st == CT_LIST_I64 || st == CT_TUPLE || st == CT_DICT_SI ||
            st == CT_DICT_II) &&
           pat->rtype != NULL &&
           ctype_of_type(tsubst_resolve(pat->rtype)) == st;
}

cg_ctype_t
cg_match_subject_ctype(const velo_ast_node_t *subj)
{
    const struct velo_lang_type *payload = NULL;
    cg_ctype_t ct = ctype_of(subj);
    (void)cg_match_opt_subject(subj, &payload, &ct);
    return ct;
}
