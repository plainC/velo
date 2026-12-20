/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The recorded `@extern` plan: every body-less `@extern`
 * task's C slots and return, classified once over the checked AST. The rule
 * and its readers are in extern_plan.h. */

#include "velo/lang/extern_plan.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/extern_abi.h" /* the POS bits */
#include "velo/lang/extern_ffi.h"
#include "velo/lang/meta.h"
#include "velo/lang/type.h"
#include "velo/module.h" /* velo_module_arg_kind_t (a coroutine's args) */
#include "velo/types.h"

/* Is @p ann the UNQUALIFIED annotation spelled @p name (a reserved type
 * name)? A dotted `m.str` is module m's type, never the reserved one. */
static bool
ann_is(const velo_ast_node_t *ann, const char *name)
{
    size_t len = strlen(name);
    return ann != NULL && ann->text != NULL && ann->a == NULL &&
           ann->text_len == len && memcmp(ann->text, name, len) == 0;
}

/* The row @p ann names, or VELO_EXTERN_NOT_SCALAR. `None` is VOID. A
 * DOTTED name (`lib.i32`, a module struct named like a row) names no row
 * -- the checker resolves it as the struct, and so does
 * the plan, through its recorded type. */
static int
ann_row(const velo_ast_node_t *ann)
{
    return velo_lang_extern_ann_ctype(ann, true);
}

/* THE struct an annotation names: the checker's RECORDED type, never a name
 * lookup (a name scan would find a local
 * same-named struct for a dotted `m.S` and swap two modules' `S`
 * layouts). NULL when the annotation carries no struct type -- for a struct
 * position that means an unchecked program, and the plan fails closed. */
static const velo_ast_node_t *
ann_struct(const velo_ast_node_t *ann)
{
    if (ann == NULL || ann->rtype == NULL ||
        ann->rtype->kind != VELO_LT_STRUCT || ann->rtype->sdecl == NULL ||
        ann->rtype->sdecl->kind != VELO_AST_STRUCT_DECL) {
        return NULL;
    }
    return ann->rtype->sdecl;
}

/* The ABI kind of a VIEW field annotation @p ann: its row, STR for `str`,
 * else HANDLE. */
static velo_extern_ctype_t
extern_field_kind(const velo_ast_node_t *ann)
{
    if (ann == NULL) {
        return VELO_EXTERN_VOID;
    }
    if (ann_is(ann, "str")) {
        return VELO_EXTERN_STR;
    }
    int ct = ann_row(ann);
    return ct != VELO_EXTERN_NOT_SCALAR ? (velo_extern_ctype_t)ct
                                        : VELO_EXTERN_HANDLE;
}

void
velo_lang_extern_view_model(const velo_ast_node_t *sdecl,
                            velo_extern_struct_layout_t *layout)
{
    memset(layout, 0, sizeof(*layout));
    size_t nf = sdecl->items.count < VELO_EXTERN_MAX_FIELDS
                    ? sdecl->items.count
                    : VELO_EXTERN_MAX_FIELDS;
    layout->nfields = (uint8_t)nf;
    for (size_t j = 0; j < nf; j++) {
        layout->field_kinds[j] =
            (uint8_t)extern_field_kind(sdecl->items.items[j]->a);
    }
    velo_lang_extern_layout_finish(layout);
}

/* The coroutine argument kind of a parameter annotation (the checker
 * restricts these to Chan / int / float / bool / str). */
static uint8_t
coro_kind(const velo_ast_node_t *ann)
{
    if (ann_is(ann, "str")) {
        return VELO_MODULE_ARG_STR;
    }
    if (ann_is(ann, "float")) {
        return VELO_MODULE_ARG_FLOAT;
    }
    if (ann_is(ann, "bool")) {
        return VELO_MODULE_ARG_BOOL;
    }
    if (ann_is(ann, "Chan")) {
        return VELO_MODULE_ARG_CHAN;
    }
    return VELO_MODULE_ARG_INT;
}

/* The plan build's state: the plan being filled, the first refusal. */
typedef struct {
    velo_lang_extern_plan_t *plan;
    velo_error_code_t rc;
    const velo_ast_node_t *bad;
} build_t;

static void
refuse(build_t *b, velo_error_code_t rc, const velo_ast_node_t *at)
{
    if (b->rc == VELO_SUCCESS) {
        b->rc = rc;
        b->bad = at;
    }
}

/* @p sdecl's modelled layout, owned by the plan (freed with it), every field
 * a row admitting VELO_EXTERN_POS_FIELD. NULL (refused) otherwise. */
static velo_extern_struct_layout_t *
model_struct(build_t *b, const velo_ast_node_t *sdecl,
             const velo_ast_node_t *at)
{
    velo_extern_struct_layout_t *lay = calloc(1, sizeof(*lay));
    if (lay == NULL) {
        refuse(b, VELO_ERROR_OUT_OF_MEMORY, at);
        return NULL;
    }
    bool ok = velo_lang_extern_struct_model(sdecl, lay);
    for (uint8_t f = 0; ok && f < lay->nfields; f++) {
        ok = (velo_lang_extern_ctype_positions(
                  (velo_extern_ctype_t)lay->field_kinds[f]) &
              VELO_EXTERN_POS_FIELD) != 0;
    }
    if (!ok) {
        free(lay);
        refuse(b, VELO_ERROR_LANG_TYPE, at);
        return NULL;
    }
    return lay;
}

/* Append a slot to @p dp (the checker bounds the C arity; a plan that
 * overflows is refused, never truncated). */
static velo_lang_extern_slot_t *
add_slot(build_t *b, velo_lang_extern_decl_plan_t *dp, size_t param,
         int velo_arg, velo_extern_ctype_t kind, const velo_ast_node_t *ann)
{
    if (dp->nslots >= VELO_EXTERN_MAX_PARAMS) {
        refuse(b, VELO_ERROR_LANG_TYPE, dp->decl);
        return NULL;
    }
    velo_lang_extern_slot_t *s = &dp->slots[dp->nslots++];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->param = (uint8_t)param;
    s->velo_arg = (int8_t)velo_arg;
    s->ann = ann;
    return s;
}

/* A scalar row in position @p pos: refused unless the row admits it. */
static bool
row_admits(int ct, unsigned pos)
{
    return ct != VELO_EXTERN_NOT_SCALAR &&
           (velo_lang_extern_ctype_positions((velo_extern_ctype_t)ct) & pos) !=
               0;
}

/* Classify blocking extern @p d's parameters and return into @p dp. */
static void
plan_blocking(build_t *b, velo_lang_extern_decl_plan_t *dp,
              const velo_lang_meta_extern_t *ext)
{
    const velo_ast_node_t *d = dp->decl;
    int velo_arg = 0;
    for (size_t p = 0; p < d->items.count && b->rc == VELO_SUCCESS; p++) {
        const velo_ast_node_t *param = d->items.items[p];
        const velo_ast_node_t *ann = param->a;
        dp->first_slot[p] = dp->nslots;
        const velo_ast_node_t *inner = NULL;
        if (velo_lang_extern_emit_type(ann, NULL)) {
            (void)add_slot(b, dp, p, velo_arg++, VELO_EXTERN_EMIT_FN, ann);
            (void)add_slot(b, dp, p, -1, VELO_EXTERN_EMIT_ENV, ann);
            dp->nemits++;
            continue;
        }
        if (velo_lang_extern_out_type(ann, &inner)) {
            if (inner == NULL) {
                refuse(b, VELO_ERROR_LANG_TYPE, param);
                return;
            }
            velo_lang_extern_slot_t *s =
                add_slot(b, dp, p, -1, VELO_EXTERN_HANDLE, inner);
            if (s == NULL) {
                return;
            }
            s->out = true;
            dp->nouts++;
            int oc = ann_row(inner);
            if (oc != VELO_EXTERN_NOT_SCALAR) {
                if (!row_admits(oc, VELO_EXTERN_POS_OUT)) {
                    refuse(b, VELO_ERROR_LANG_TYPE, param);
                    return;
                }
                s->out_kind = (velo_extern_ctype_t)oc;
            } else {
                s->out_kind = VELO_EXTERN_HANDLE;
                s->sdecl = ann_struct(inner);
                if (s->sdecl == NULL) {
                    refuse(b, VELO_ERROR_INVALID_ARGUMENT, param);
                    return;
                }
            }
            continue;
        }
        if (ext->array_len != NULL && (velo_lang_extern_u8_array_type(ann) ||
                                       velo_lang_extern_u8_buf_type(ann))) {
            (void)add_slot(b, dp, p, velo_arg++,
                           velo_lang_extern_u8_buf_type(ann)
                               ? VELO_EXTERN_U8_BUF
                               : VELO_EXTERN_U8_ARRAY,
                           ann);
            (void)add_slot(b, dp, p, -1, VELO_EXTERN_ARRAY_LEN, ann);
            dp->narraylens++;
            continue;
        }
        /* an UNCOUNTED `Array[T]` (any dtype; an `Array[U8]`
         * WITH `array_len=` took the counted arm just above), one C slot. */
        if (velo_lang_extern_array_ptr_type(ann, NULL)) {
            (void)add_slot(b, dp, p, velo_arg++, VELO_EXTERN_ARRAY_PTR, ann);
            continue;
        }
        if (ann_is(ann, "str")) {
            (void)add_slot(b, dp, p, velo_arg++, VELO_EXTERN_STR, ann);
            continue;
        }
        if (ann_is(ann, "List")) {
            (void)add_slot(b, dp, p, velo_arg++, VELO_EXTERN_STR_ARRAY, ann);
            continue;
        }
        int ct = ann_row(ann);
        if (ct != VELO_EXTERN_NOT_SCALAR) {
            if (!row_admits(ct, VELO_EXTERN_POS_ARG)) {
                refuse(b, VELO_ERROR_LANG_TYPE, param);
                return;
            }
            (void)add_slot(b, dp, p, velo_arg++, (velo_extern_ctype_t)ct, ann);
            continue;
        }
        const velo_ast_node_t *sd = ann_struct(ann);
        if (sd == NULL) {
            refuse(b, VELO_ERROR_INVALID_ARGUMENT, param);
            return;
        }
        velo_lang_extern_slot_t *s = add_slot(
            b, dp, p, velo_arg++,
            sd->flag ? VELO_EXTERN_HANDLE : VELO_EXTERN_STRUCT_PTR, ann);
        if (s == NULL) {
            return;
        }
        s->sdecl = sd;
        if (!sd->flag) {
            s->layout = model_struct(b, sd, param);
        }
    }
    if (b->rc != VELO_SUCCESS) {
        return;
    }
    /* The return. */
    const velo_ast_node_t *ra = d->a;
    velo_lang_extern_slot_t *r = &dp->ret;
    r->ann = ra;
    int rc = ann_row(ra);
    if (ra == NULL || rc == VELO_EXTERN_VOID) {
        r->kind = VELO_EXTERN_VOID;
    } else if (ann_is(ra, "str")) {
        r->kind = VELO_EXTERN_STR;
    } else if (rc != VELO_EXTERN_NOT_SCALAR) {
        if (!row_admits(rc, VELO_EXTERN_POS_RET)) {
            refuse(b, VELO_ERROR_LANG_TYPE, d);
            return;
        }
        r->kind = (velo_extern_ctype_t)rc;
    } else {
        const velo_ast_node_t *sd = ann_struct(ra);
        if (sd == NULL) {
            refuse(b, VELO_ERROR_INVALID_ARGUMENT, d);
            return;
        }
        r->sdecl = sd;
        if (sd->flag) {
            r->kind = VELO_EXTERN_HANDLE;
        } else {
            r->kind = VELO_EXTERN_STRUCT_VAL;
            r->layout = model_struct(b, sd, d);
        }
    }
}

/* Is @p d an `@extern` task this plan covers (blocking or coroutine; never
 * a `@native`, never a bodied task)? Fills @p ext. */
static bool
is_extern_task(const velo_ast_node_t *d, velo_lang_meta_extern_t *ext)
{
    return d->kind == VELO_AST_TASK_DECL && d->b == NULL &&
           !velo_lang_meta_is_native(d) &&
           velo_lang_meta_extern(d, ext, NULL) == VELO_SUCCESS;
}

static int
key_cmp(const void *a, const void *b)
{
    uintptr_t x =
        (uintptr_t)(*(const velo_lang_extern_decl_plan_t *const *)a)->decl;
    uintptr_t y =
        (uintptr_t)(*(const velo_lang_extern_decl_plan_t *const *)b)->decl;
    return x < y ? -1 : x > y ? 1 : 0;
}

velo_error_code_t
velo_lang_extern_plan_create(const velo_ast_node_t *program,
                             velo_lang_extern_plan_t **out,
                             const velo_ast_node_t **bad)
{
    if (bad != NULL) {
        *bad = NULL;
    }
    if (program == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    velo_lang_extern_plan_t *plan = calloc(1, sizeof(*plan));
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    size_t n = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        velo_lang_meta_extern_t ext;
        n += is_extern_task(program->items.items[i], &ext) ? 1 : 0;
    }
    build_t b = {.plan = plan, .rc = VELO_SUCCESS, .bad = NULL};
    if (n == 0) {
        *out = plan; /* no `@extern`: the empty plan */
        return VELO_SUCCESS;
    }
    plan->decls = calloc(n, sizeof(*plan->decls));
    plan->by_key =
        (const velo_lang_extern_decl_plan_t **)calloc(n, sizeof(*plan->by_key));
    if (plan->decls == NULL || plan->by_key == NULL) {
        velo_lang_extern_plan_destroy(plan);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    size_t ncoros = 0;
    for (size_t i = 0; i < program->items.count && b.rc == VELO_SUCCESS; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        velo_lang_meta_extern_t ext;
        if (!is_extern_task(d, &ext)) {
            continue;
        }
        velo_lang_extern_decl_plan_t *dp = &plan->decls[plan->n_decls];
        plan->by_key[plan->n_decls] = dp;
        plan->n_decls++;
        dp->decl = d;
        dp->runtime = (uint8_t)ext.runtime;
        dp->coroutine = ext.coroutine;
        size_t np = d->items.count < VELO_EXTERN_MAX_PARAMS
                        ? d->items.count
                        : VELO_EXTERN_MAX_PARAMS;
        dp->nparams = (uint8_t)np;
        if (ext.coroutine) {
            dp->coro_index = (uint32_t)ncoros++;
            for (size_t p = 0; p < np; p++) {
                dp->coro_kinds[p] = coro_kind(d->items.items[p]->a);
            }
            continue;
        }
        if (d->items.count > VELO_EXTERN_MAX_PARAMS) {
            refuse(&b, VELO_ERROR_LANG_TYPE, d);
            break;
        }
        plan_blocking(&b, dp, &ext);
    }
    if (b.rc != VELO_SUCCESS) {
        if (bad != NULL) {
            *bad = b.bad;
        }
        velo_lang_extern_plan_destroy(plan);
        return b.rc;
    }
    if (plan->n_decls > 1) {
        qsort((void *)plan->by_key, plan->n_decls, sizeof(*plan->by_key),
              key_cmp);
    }
    *out = plan;
    return VELO_SUCCESS;
}

void
velo_lang_extern_plan_destroy(velo_lang_extern_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    for (size_t i = 0; i < plan->n_decls; i++) {
        velo_lang_extern_decl_plan_t *dp = &plan->decls[i];
        for (uint8_t s = 0; s < dp->nslots; s++) {
            free((void *)dp->slots[s].layout);
        }
        free((void *)dp->ret.layout);
    }
    free((void *)plan->by_key);
    free(plan->decls);
    free(plan);
}

const velo_lang_extern_decl_plan_t *
velo_lang_extern_plan_find(const velo_lang_extern_plan_t *plan,
                           const velo_ast_node_t *decl)
{
    if (plan == NULL || decl == NULL || plan->n_decls == 0) {
        return NULL;
    }
    size_t lo = 0;
    size_t hi = plan->n_decls;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const velo_ast_node_t *k = plan->by_key[mid]->decl;
        if (k == decl) {
            return plan->by_key[mid];
        }
        if ((uintptr_t)k < (uintptr_t)decl) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

const velo_lang_extern_slot_t *
velo_lang_extern_plan_param(const velo_lang_extern_decl_plan_t *dp, size_t p)
{
    return &dp->slots[dp->first_slot[p]];
}

const char *
velo_lang_extern_kind_name(velo_extern_ctype_t kind)
{
    switch (kind) {
#define EXTERN_KIND_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                \
    case VELO_EXTERN_##ID:                                                     \
        return (NAME);
        VELO_EXTERN_SCALAR_ROWS(EXTERN_KIND_ROW)
#undef EXTERN_KIND_ROW
    case VELO_EXTERN_VOID:
        return "None";
    case VELO_EXTERN_HANDLE:
        return "handle";
    case VELO_EXTERN_STRUCT_PTR:
        return "struct*";
    case VELO_EXTERN_STRUCT_VAL:
        return "struct";
    case VELO_EXTERN_STR:
        return "str";
    case VELO_EXTERN_STR_ARRAY:
        return "List[str]";
    case VELO_EXTERN_U8_ARRAY:
        return "List[u8]";
    case VELO_EXTERN_U8_BUF:
        return "Array[U8]";
    case VELO_EXTERN_ARRAY_LEN:
        return "array_len";
    case VELO_EXTERN_EMIT_FN:
        return "emit_fn";
    case VELO_EXTERN_EMIT_ENV:
        return "emit_env";
    case VELO_EXTERN_ARRAY_PTR:
        return "Array[T]*";
    }
    return "?";
}

/* The coroutine argument kind's dump spelling. */
static const char *
coro_kind_name(uint8_t k)
{
    switch ((velo_module_arg_kind_t)k) {
    case VELO_MODULE_ARG_INT:
        return "int";
    case VELO_MODULE_ARG_FLOAT:
        return "float";
    case VELO_MODULE_ARG_BOOL:
        return "bool";
    case VELO_MODULE_ARG_STR:
        return "str";
    case VELO_MODULE_ARG_CHAN:
        return "Chan";
    }
    return "?";
}

static void
print_struct(FILE *out, const velo_ast_node_t *sd)
{
    if (sd != NULL) {
        fprintf(out, " (%.*s)", (int)sd->text_len, sd->text);
    }
}

size_t
velo_lang_extern_plan_print(const velo_lang_extern_plan_t *plan, FILE *out)
{
    size_t printed = 0;
    for (size_t i = 0; plan != NULL && i < plan->n_decls; i++) {
        const velo_lang_extern_decl_plan_t *dp = &plan->decls[i];
        const velo_ast_node_t *d = dp->decl;
        if (d->mod_id != 0) {
            continue;
        }
        printed++;
        if (dp->coroutine) {
            fprintf(out, "extern-plan: %.*s@%u: coroutine\n", (int)d->text_len,
                    d->text, d->line);
            for (uint8_t p = 0; p < dp->nparams; p++) {
                fprintf(out, "  arg %u: %s\n", (unsigned)p,
                        coro_kind_name(dp->coro_kinds[p]));
            }
            continue;
        }
        static const char *const rt[] = {"inline", "complex", "noreturn"};
        fprintf(
            out, "extern-plan: %.*s@%u: c-arity %u velo-arity %u runtime %s\n",
            (int)d->text_len, d->text, d->line, (unsigned)dp->nslots,
            (unsigned)(dp->nslots - dp->nouts - dp->nemits - dp->narraylens),
            dp->runtime < 3 ? rt[dp->runtime] : "?");
        for (uint8_t s = 0; s < dp->nslots; s++) {
            const velo_lang_extern_slot_t *sl = &dp->slots[s];
            fprintf(out, "  slot %u: %s param %u", (unsigned)s,
                    velo_lang_extern_kind_name(sl->kind), (unsigned)sl->param);
            if (sl->velo_arg >= 0) {
                fprintf(out, " arg %d", (int)sl->velo_arg);
            }
            if (sl->out) {
                fprintf(out, " out %s",
                        velo_lang_extern_kind_name(sl->out_kind));
            }
            print_struct(out, sl->sdecl);
            fputc('\n', out);
        }
        fprintf(out, "  ret: %s", velo_lang_extern_kind_name(dp->ret.kind));
        print_struct(out, dp->ret.sdecl);
        fputc('\n', out);
    }
    return printed;
}

/* ------------------------------------------------------ the recorder --- */

/* The one installed sink (a test's): a single-threaded test instrument,
 * never installed by the product. */
static velo_lang_extern_rec_sink_t g_sink;
static bool g_sink_on;

void
velo_lang_extern_rec_install(const velo_lang_extern_rec_sink_t *sink)
{
    g_sink_on = sink != NULL;
    if (sink != NULL) {
        g_sink = *sink;
    }
}

bool
velo_lang_extern_rec_active(void)
{
    return g_sink_on;
}

void
velo_lang_extern_rec_note(const velo_lang_extern_rec_event_t *ev)
{
    if (g_sink_on && ev != NULL && g_sink.note != NULL) {
        g_sink.note(g_sink.ctx, ev);
    }
}
