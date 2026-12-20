/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The shared capture plan. Design:
 * docs/function-values-design.md §3.3; the rule and the readers are
 * capture_plan.h's.
 *
 * HOW IT IS BUILT. The VM's former lambda_collect_captures, moved here
 * verbatim in shape: one walk per lambda over its body expression, a
 * `bound` stack of the names bound INSIDE the lambda (its own parameters,
 * then -- within their own subtrees only -- a nested lambda's parameters and
 * a comprehension's loop variable), a free identifier that is an enclosing
 * local appended once, in first-appearance order. The one change is the
 * "is this an enclosing local" test: the VM asked its own slot table
 * (`local_get`), native asked a flat scan of the task (`is_bound_in_task`);
 * this plan asks the checker's stamps (capture_plan.h, THE RULE). */

#include "velo/lang/capture_plan.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/type.h"

/* ------------------------------------------------------- the builder --- */

typedef struct {
    const char *name;
    uint32_t len;
} cp_name_t;

typedef struct {
    velo_lang_capture_plan_t *plan;
    size_t sets_cap;
    /* The names bound inside the lambda being walked, innermost last. */
    cp_name_t *bound;
    size_t nbound;
    size_t bound_cap;
    /* The set being built. */
    velo_lang_capture_entry_t caps[VELO_LANG_MAX_CAPTURES];
    uint32_t ncaps;
    /* Why the build stopped (VELO_SUCCESS while it runs). */
    velo_error_code_t rc;
    const velo_ast_node_t *bad;
} cp_t;

static bool
cp_name_eq(const char *a, uint32_t alen, const char *b, uint32_t blen)
{
    return alen == blen && memcmp(a, b, alen) == 0;
}

static bool
cp_is_bound(const cp_t *b, const char *name, uint32_t len)
{
    for (size_t i = 0; i < b->nbound; i++) {
        if (cp_name_eq(b->bound[i].name, b->bound[i].len, name, len)) {
            return true;
        }
    }
    return false;
}

static bool
cp_is_captured(const cp_t *b, const char *name, uint32_t len)
{
    for (uint32_t i = 0; i < b->ncaps; i++) {
        if (cp_name_eq(b->caps[i].name, b->caps[i].name_len, name, len)) {
            return true;
        }
    }
    return false;
}

static bool
cp_push_bound(cp_t *b, const char *name, uint32_t len)
{
    if (b->nbound == b->bound_cap) {
        size_t nc = b->bound_cap == 0 ? 16 : b->bound_cap * 2;
        cp_name_t *nb = (cp_name_t *)realloc(b->bound, nc * sizeof *nb);
        if (nb == NULL) {
            b->rc = VELO_ERROR_OUT_OF_MEMORY;
            return false;
        }
        b->bound = nb;
        b->bound_cap = nc;
    }
    b->bound[b->nbound++] = (cp_name_t){name, len};
    return true;
}

/* THE RULE (capture_plan.h): an IDENT is a capture when it is neither
 * bound inside the lambda nor already captured and the checker stamped it
 * as a value read of a local -- a static type and no resolved declaration
 * (a task-as-value carries one; a callee / type / module name carries no
 * type at all). */
static bool
cp_ident_is_local(const velo_ast_node_t *n)
{
    return n->rtype != NULL && n->resolved_decl == NULL;
}

static void
cp_walk(cp_t *b, const velo_ast_node_t *lam, const velo_ast_node_t *node)
{
    if (node == NULL || b->rc != VELO_SUCCESS) {
        return;
    }
    if (node->kind == VELO_AST_IDENT) {
        if (cp_is_bound(b, node->text, node->text_len) ||
            cp_is_captured(b, node->text, node->text_len) ||
            !cp_ident_is_local(node)) {
            return;
        }
        if (b->ncaps >= VELO_LANG_MAX_CAPTURES) {
            b->rc = VELO_ERROR_LANG_RUNTIME;
            b->bad = lam;
            return;
        }
        b->caps[b->ncaps++] = (velo_lang_capture_entry_t){
            .name = node->text,
            .name_len = node->text_len,
            .ref = node,
            .type = node->rtype,
        };
        return;
    }
    /* A nested lambda binds its parameters within its body only. */
    if (node->kind == VELO_AST_LAMBDA) {
        size_t saved = b->nbound;
        for (size_t i = 0; i < node->items.count; i++) {
            const velo_ast_node_t *p = node->items.items[i];
            if (!cp_push_bound(b, p->text, p->text_len)) {
                return;
            }
        }
        cp_walk(b, lam, node->a);
        b->nbound = saved;
        return;
    }
    /* A comprehension: the iterable (c) is in the outer scope; the element
     * (a), the dict value (b) and the filters (items) see the loop var. */
    if (node->kind == VELO_AST_COMPREHENSION) {
        cp_walk(b, lam, node->c);
        size_t saved = b->nbound;
        if (!cp_push_bound(b, node->text, node->text_len)) {
            return;
        }
        cp_walk(b, lam, node->a);
        cp_walk(b, lam, node->b);
        for (size_t i = 0; i < node->items.count; i++) {
            cp_walk(b, lam, node->items.items[i]);
        }
        b->nbound = saved;
        return;
    }
    if (velo_ast_is_chain(node)) {
        /* A flat operator chain: its children in a loop. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(node, &kids, &nk)) {
            b->rc = VELO_ERROR_OUT_OF_MEMORY;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            cp_walk(b, lam, kids[i]);
        }
        free((void *)kids);
        return;
    }
    /* A KWARG's name is not an expression; only its value (a) is walked. */
    cp_walk(b, lam, node->a);
    if (node->kind != VELO_AST_KWARG) {
        cp_walk(b, lam, node->b);
        cp_walk(b, lam, node->c);
        for (size_t i = 0; i < node->items.count; i++) {
            cp_walk(b, lam, node->items.items[i]);
        }
    }
}

/* Append @p lam's set (its body walked with its parameters bound). */
static void
cp_add_lambda(cp_t *b, const velo_ast_node_t *owner,
              const velo_ast_node_t *encl, const velo_ast_node_t *lam)
{
    velo_lang_capture_plan_t *p = b->plan;
    if (lam->rtype == NULL) {
        /* An unchecked lambda: every IDENT under it is unstamped too, so the
         * walk would report no captures -- fail closed instead. */
        b->rc = VELO_ERROR_INVALID_ARGUMENT;
        b->bad = lam;
        return;
    }
    b->nbound = 0;
    b->ncaps = 0;
    for (size_t i = 0; i < lam->items.count; i++) {
        const velo_ast_node_t *prm = lam->items.items[i];
        if (!cp_push_bound(b, prm->text, prm->text_len)) {
            return;
        }
    }
    cp_walk(b, lam, lam->a);
    if (b->rc != VELO_SUCCESS) {
        return;
    }
    velo_lang_capture_entry_t *caps = NULL;
    if (b->ncaps > 0) {
        caps = (velo_lang_capture_entry_t *)malloc(b->ncaps * sizeof *caps);
        if (caps == NULL) {
            b->rc = VELO_ERROR_OUT_OF_MEMORY;
            return;
        }
        memcpy(caps, b->caps, b->ncaps * sizeof *caps);
    }
    if (p->n_sets == b->sets_cap) {
        size_t nc = b->sets_cap == 0 ? 8 : b->sets_cap * 2;
        velo_lang_capture_set_t *ns =
            (velo_lang_capture_set_t *)realloc(p->sets, nc * sizeof *ns);
        if (ns == NULL) {
            free(caps);
            b->rc = VELO_ERROR_OUT_OF_MEMORY;
            return;
        }
        p->sets = ns;
        b->sets_cap = nc;
    }
    p->sets[p->n_sets++] = (velo_lang_capture_set_t){.lambda = lam,
                                                     .encl = encl,
                                                     .owner = owner,
                                                     .caps = caps,
                                                     .count = b->ncaps};
}

/* Every lambda under @p node, outer before inner, in source order. */
static void
cp_find_lambdas(cp_t *b, const velo_ast_node_t *owner,
                const velo_ast_node_t *encl, const velo_ast_node_t *node)
{
    if (node == NULL || b->rc != VELO_SUCCESS) {
        return;
    }
    if (node->kind == VELO_AST_LAMBDA) {
        cp_add_lambda(b, owner, encl, node);
    }
    if (velo_ast_is_chain(node)) {
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(node, &kids, &nk)) {
            b->rc = VELO_ERROR_OUT_OF_MEMORY;
            return;
        }
        for (size_t i = 0; i < nk; i++) {
            cp_find_lambdas(b, owner, encl, kids[i]);
        }
        free((void *)kids);
        return;
    }
    cp_find_lambdas(b, owner, encl, node->a);
    cp_find_lambdas(b, owner, encl, node->b);
    cp_find_lambdas(b, owner, encl, node->c);
    for (size_t i = 0; i < node->items.count; i++) {
        cp_find_lambdas(b, owner, encl, node->items.items[i]);
    }
}

/* @p d is a task, or a method of @p owner (a struct / enum, else NULL). */
static void
cp_walk_decl(cp_t *b, const velo_ast_node_t *owner, const velo_ast_node_t *d)
{
    if (d == NULL || b->rc != VELO_SUCCESS) {
        return;
    }
    if (d->kind == VELO_AST_TASK_DECL) {
        /* The parameters (a default is an expression) and the body. */
        for (size_t i = 0; i < d->items.count; i++) {
            cp_find_lambdas(b, owner, d, d->items.items[i]);
        }
        cp_find_lambdas(b, owner, d, d->b);
    } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                d->kind == VELO_AST_ENUM_DECL) &&
               d->b != NULL) {
        for (size_t j = 0; j < d->b->items.count; j++) {
            cp_walk_decl(b, d, d->b->items.items[j]);
        }
    }
}

void
velo_lang_capture_plan_destroy(velo_lang_capture_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    for (size_t i = 0; i < plan->n_sets; i++) {
        free((void *)plan->sets[i].caps);
    }
    free(plan->sets);
    free(plan);
}

velo_error_code_t
velo_lang_capture_plan_create(const velo_ast_node_t *program,
                              velo_lang_capture_plan_t **out,
                              const velo_ast_node_t **bad)
{
    if (bad != NULL) {
        *bad = NULL;
    }
    if (out != NULL) {
        *out = NULL;
    }
    if (program == NULL || out == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    velo_lang_capture_plan_t *plan =
        (velo_lang_capture_plan_t *)calloc(1, sizeof *plan);
    if (plan == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    cp_t b = {.plan = plan, .rc = VELO_SUCCESS};
    for (size_t i = 0; i < program->items.count && b.rc == VELO_SUCCESS; i++) {
        cp_walk_decl(&b, NULL, program->items.items[i]);
    }
    free(b.bound);
    if (b.rc != VELO_SUCCESS) {
        if (bad != NULL) {
            *bad = b.bad;
        }
        velo_lang_capture_plan_destroy(plan);
        return b.rc;
    }
    *out = plan;
    return VELO_SUCCESS;
}

/* A linear scan: a program holds a handful of lambdas and each backend asks
 * a few times per lambda (the fault plan's hashed index answers a lookup per
 * STATEMENT; this one answers a lookup per LAMBDA). */
const velo_lang_capture_set_t *
velo_lang_capture_plan_find(const velo_lang_capture_plan_t *plan,
                            const velo_ast_node_t *lambda)
{
    if (plan == NULL || lambda == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < plan->n_sets; i++) {
        if (plan->sets[i].lambda == lambda) {
            return &plan->sets[i];
        }
    }
    return NULL;
}

/* --------------------------------------------------------- the print --- */

static void
cp_print_decl_name(const velo_lang_capture_set_t *s, FILE *out)
{
    if (s->owner != NULL) {
        fprintf(out, "%.*s.", (int)s->owner->text_len, s->owner->text);
    }
    fprintf(out, "%.*s", (int)s->encl->text_len, s->encl->text);
}

/* The language's own spelling of @p t where the type record carries it;
 * `func` / `var` / `errunion` / `Array` are dump placeholders for the kinds
 * whose spelling lives elsewhere (capture_plan.h's print doc). */
void
velo_lang_type_spell(const velo_lang_type_t *t, FILE *out)
{
    if (t == NULL) {
        fputs("?", out);
        return;
    }
    if (t->nullable) {
        velo_lang_type_t payload = *t;
        payload.nullable = false;
        velo_lang_type_spell(&payload, out);
        fputs(" | None", out);
        return;
    }
    switch (t->kind) {
    case VELO_LT_ANY:
        fputs("any", out);
        return;
    case VELO_LT_INT:
        fputs("int", out);
        return;
    case VELO_LT_FLOAT:
        fputs("float", out);
        return;
    case VELO_LT_BOOL:
        fputs("bool", out);
        return;
    case VELO_LT_NONE:
        fputs("None", out);
        return;
    case VELO_LT_STRING:
        fputs("str", out);
        return;
    case VELO_LT_CHAR:
        fputs("char", out);
        return;
    case VELO_LT_BYTES:
        fputs("bytes", out);
        return;
    case VELO_LT_RANGE:
        fputs("range", out);
        return;
    case VELO_LT_FILE:
        fputs("File", out);
        return;
    case VELO_LT_SOCKET:
        fputs("Socket", out);
        return;
    case VELO_LT_FUNC:
        fputs("func", out);
        return;
    case VELO_LT_VAR:
        fputs("var", out);
        return;
    case VELO_LT_ERRUNION:
        fputs("errunion", out);
        return;
    case VELO_LT_OPTIONAL:
        velo_lang_type_spell(t->elem, out);
        fputs(" | None", out);
        return;
    case VELO_LT_ARRAY:
        fputs("Array", out);
        return;
    case VELO_LT_HANDLE:
        /* A slot kind only (type.h): no type record carries it. */
        fputs("handle", out);
        return;
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_ENUM:
    case VELO_LT_SUM:
        if (t->sdecl != NULL) {
            fprintf(out, "%.*s", (int)t->sdecl->text_len, t->sdecl->text);
        } else {
            fputs("?", out);
        }
        return;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_FUTURE:
    case VELO_LT_CHAN:
        fputs(t->kind == VELO_LT_LIST     ? "List["
              : t->kind == VELO_LT_SET    ? "Set["
              : t->kind == VELO_LT_FUTURE ? "Future["
                                          : "Chan[",
              out);
        velo_lang_type_spell(t->elem, out);
        fputs("]", out);
        return;
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
        fputs(t->kind == VELO_LT_SHARED_SET ? "shared Set[" : "shared List[",
              out);
        velo_lang_type_spell(t->elem, out);
        fputs("]", out);
        return;
    case VELO_LT_DICT:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SERVED_DICT:
        fputs(t->kind == VELO_LT_DICT          ? "Dict["
              : t->kind == VELO_LT_SERVED_DICT ? "served Dict["
                                               : "shared Dict[",
              out);
        velo_lang_type_spell(t->key, out);
        fputs(", ", out);
        velo_lang_type_spell(t->elem, out);
        fputs("]", out);
        return;
    case VELO_LT_TUPLE:
        fputs("Tuple[", out);
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (i > 0) {
                fputs(", ", out);
            }
            velo_lang_type_spell(t->elems != NULL ? t->elems[i] : NULL, out);
        }
        fputs("]", out);
        return;
    }
    fputs("?", out);
}

static void
cp_print_set(const velo_lang_capture_set_t *s, FILE *out)
{
    fputs("lambda: ", out);
    cp_print_decl_name(s, out);
    fprintf(out, "@%u:%u [%u]", s->lambda->line, s->lambda->col, s->count);
    for (uint32_t i = 0; i < s->count; i++) {
        const velo_lang_capture_entry_t *c = &s->caps[i];
        fprintf(out, "%s%.*s:", i == 0 ? ": " : ", ", (int)c->name_len,
                c->name);
        velo_lang_type_spell(c->type, out);
    }
    fputc('\n', out);
}

/* A task or method of module @p mod_id, not a generic template (nor a method
 * of one): the same declarations `--dump-fault-plan` prints of the main
 * module. */
static bool
cp_printable(const velo_lang_capture_set_t *s, uint16_t mod_id)
{
    return s->encl->mod_id == mod_id && !velo_ast_decl_is_generic(s->encl) &&
           !velo_ast_decl_is_generic(s->owner);
}

/* The sets of @p d (the first set's encl), in plan order. */
static void
cp_print_decl(const velo_lang_capture_plan_t *plan, size_t first, FILE *out)
{
    const velo_ast_node_t *d = plan->sets[first].encl;
    size_t n = 0;
    for (size_t i = first; i < plan->n_sets; i++) {
        n += plan->sets[i].encl == d;
    }
    fputs("capture-plan: ", out);
    cp_print_decl_name(&plan->sets[first], out);
    fprintf(out, "@%u: %zu lambda%s\n", d->line, n, n == 1 ? "" : "s");
    for (size_t i = first; i < plan->n_sets; i++) {
        if (plan->sets[i].encl == d) {
            cp_print_set(&plan->sets[i], out);
        }
    }
}

size_t
velo_lang_capture_plan_print(const velo_lang_capture_plan_t *plan,
                             uint16_t mod_id, FILE *out)
{
    if (plan == NULL || out == NULL) {
        return 0;
    }
    /* Declaration order: a set's encl is a decl of the module or a method of
     * one; walk the sets once per distinct decl, first appearance first. */
    size_t count = 0;
    for (size_t i = 0; i < plan->n_sets; i++) {
        const velo_ast_node_t *d = plan->sets[i].encl;
        bool seen = false;
        for (size_t j = 0; j < i && !seen; j++) {
            seen = plan->sets[j].encl == d;
        }
        if (!seen && cp_printable(&plan->sets[i], mod_id)) {
            cp_print_decl(plan, i, out);
            count++;
        }
    }
    return count;
}
