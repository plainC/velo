/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_names.c
 * @brief One emit's by-name index of the unit's items (cg_names_*): the
 * flat-name lookups (find_struct_by_name, find_task_by_name, find_enum_by_
 * name) ask velo_ast_reachable_as of the items that could answer, the ones
 * spelled like the name or like the real name behind an alias of it, instead
 * of every item.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* One `from X import <real> as <alias>` item of the unit's imports. */
typedef struct {
    const velo_ast_node_t *nm; /* text = the real name, a->text the alias */
    int32_t next;              /* the next alias row in its bucket, or -1 */
} cg_alias_row_t;

struct cg_names {
    const velo_ast_node_t *prog;
    /* The unit's items when the index was built. */
    const velo_ast_node_t **items;
    size_t n;
    int32_t *next;    /* per item: the next item in its name bucket, or -1 */
    int32_t *by_name; /* nbuckets heads, -1 empty */
    cg_alias_row_t *aliases;
    size_t naliases;
    int32_t *by_alias; /* nbuckets heads, by alias text */
    size_t nbuckets;   /* a power of two */
    bool built;        /* every row filled (an OOM destroy has none) */
};

static size_t
names_bucket(const cg_names_t *x, const char *s, uint32_t len)
{
    uint32_t h = 2166136261u; /* FNV-1a */
    for (uint32_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)s[i]) * 16777619u;
    }
    return h & (x->nbuckets - 1);
}

static bool
text_is(const char *a, uint32_t al, const char *b, uint32_t bl)
{
    return al == bl && (al == 0 || memcmp(a, b, al) == 0);
}

cg_names_t *
cg_names_create(const velo_ast_node_t *prog)
{
    size_t n = prog->items.count;
    size_t na = 0;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *imp = prog->items.items[i];
        for (size_t k = 0; imp->kind == VELO_AST_IMPORT && k < imp->items.count;
             k++) {
            na += imp->items.items[k]->a != NULL;
        }
    }
    cg_names_t *x = calloc(1, sizeof *x);
    if (x == NULL) {
        return NULL;
    }
    x->prog = prog;
    x->n = n;
    x->nbuckets = 64;
    while (x->nbuckets < n * 2) {
        x->nbuckets *= 2;
    }
    x->items =
        (const velo_ast_node_t **)malloc((n > 0 ? n : 1) * sizeof *x->items);
    x->next = malloc((n > 0 ? n : 1) * sizeof *x->next);
    x->by_name = malloc(x->nbuckets * sizeof *x->by_name);
    x->aliases = malloc((na > 0 ? na : 1) * sizeof *x->aliases);
    x->by_alias = malloc(x->nbuckets * sizeof *x->by_alias);
    if (x->items == NULL || x->next == NULL || x->by_name == NULL ||
        x->aliases == NULL || x->by_alias == NULL) {
        cg_names_destroy(x);
        return NULL;
    }
    for (size_t b = 0; b < x->nbuckets; b++) {
        x->by_name[b] = -1;
        x->by_alias[b] = -1;
    }
    /* Pushed last to first, so each bucket lists its items in item order. */
    for (size_t i = n; i-- > 0;) {
        const velo_ast_node_t *d = prog->items.items[i];
        x->items[i] = d;
        size_t b = names_bucket(x, d->text, d->text_len);
        x->next[i] = x->by_name[b];
        x->by_name[b] = (int32_t)i;
        for (size_t k = 0; d->kind == VELO_AST_IMPORT && k < d->items.count;
             k++) {
            const velo_ast_node_t *nm = d->items.items[k];
            if (nm->a == NULL) {
                continue;
            }
            size_t ab = names_bucket(x, nm->a->text, nm->a->text_len);
            x->aliases[x->naliases] = (cg_alias_row_t){nm, x->by_alias[ab]};
            x->by_alias[ab] = (int32_t)x->naliases++;
        }
    }
    x->built = true;
    return x;
}

void
cg_names_destroy(cg_names_t *x)
{
    if (x == NULL) {
        return;
    }
#ifndef NDEBUG
    /* DEBUG CROSS-CHECK: the unit's items did not change under the index. */
    if (x->built) {
        assert(x->prog->items.count == x->n);
        for (size_t i = 0; i < x->n; i++) {
            assert(x->prog->items.items[i] == x->items[i]);
        }
    }
#endif
    free((void *)x->items);
    free(x->next);
    free(x->by_name);
    free(x->aliases);
    free(x->by_alias);
    free(x);
}

/* The first of @p name's bucket's items before @p best, of @p kind, spelled
 * @p real, that @p mod reaches as @p name. */
static size_t
names_first_in(const cg_names_t *x, velo_ast_kind_t kind, uint16_t mod,
               const char *real, uint32_t rlen, const char *name, uint32_t len,
               size_t best)
{
    for (int32_t e = x->by_name[names_bucket(x, real, rlen)];
         e >= 0 && (size_t)e < best; e = x->next[e]) {
        const velo_ast_node_t *d = x->items[e];
        if (d->kind == kind && text_is(d->text, d->text_len, real, rlen) &&
            velo_ast_reachable_as(x->prog, mod, d, name, len)) {
            return (size_t)e;
        }
    }
    return best;
}

/* The scan the index stands for: the first item of @p kind @p mod reaches
 * as @p name. */
static const velo_ast_node_t *
names_scan(const velo_ast_node_t *prog, velo_ast_kind_t kind, uint16_t mod,
           const char *name, uint32_t len)
{
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == kind && velo_ast_reachable_as(prog, mod, d, name, len)) {
            return d;
        }
    }
    return NULL;
}

/* The largest unit whose index answers a Debug build checks by the scan. */
#define CG_NAMES_CROSSCHECK_MAX 256

const velo_ast_node_t *
cg_names_find(const cg_t *cg, velo_ast_kind_t kind, uint16_t mod,
              const char *name, uint32_t len)
{
    const cg_names_t *x = cg->names;
    if (x == NULL || x->prog != cg->prog) {
        return names_scan(cg->prog, kind, mod, name, len);
    }
    /* velo_ast_reachable_as answers yes only for an item spelled @p name or
     * one an alias row `<real> as <name>` names: every such row's real
     * spelling is a candidate, and the first in item order wins. */
    size_t best = names_first_in(x, kind, mod, name, len, name, len, SIZE_MAX);
    for (int32_t a = x->by_alias[names_bucket(x, name, len)]; a >= 0;
         a = x->aliases[a].next) {
        const velo_ast_node_t *nm = x->aliases[a].nm;
        if (text_is(nm->a->text, nm->a->text_len, name, len)) {
            best = names_first_in(x, kind, mod, nm->text, nm->text_len, name,
                                  len, best);
        }
    }
    const velo_ast_node_t *found = best < x->n ? x->items[best] : NULL;
    /* DEBUG CROSS-CHECK on small units: the scan agrees. */
    assert(x->n > CG_NAMES_CROSSCHECK_MAX ||
           found == names_scan(cg->prog, kind, mod, name, len));
    return found;
}
