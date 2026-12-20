/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_imports.c
 * @brief The import-scope index (velo/lang/ast_imports.h): a program's
 * IMPORT items sorted by (mod_id, import_from), a hash of each pair's run.
 */

#include "velo/lang/ast_imports.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

/* One (mod_id, import_from) pair's run in the sorted imports. */
typedef struct {
    uint32_t key; /* mod_id << 16 | import_from */
    uint32_t start;
    uint32_t count;
} pair_slot_t;

struct velo_ast_import_index {
    const velo_ast_node_t *program;
    const velo_ast_node_t **imps; /* the IMPORT items, sorted by key */
    size_t nimps;
    pair_slot_t *slots;                  /* open addressing, count 0 = empty */
    size_t nslots;                       /* a power of two */
    const velo_ast_import_index_t *prev; /* installed before this one */
};

/* The index installed on this thread (velo_ast_import_scope_begin). */
static VELO_THREAD_LOCAL const velo_ast_import_index_t *tl_import_index;

static uint32_t
pair_key(uint16_t from_mod, uint16_t import_from)
{
    return (uint32_t)from_mod << 16 | import_from;
}

static size_t
pair_home(const velo_ast_import_index_t *ix, uint32_t key)
{
    return (size_t)(key * 2654435761u) & (ix->nslots - 1);
}

static const pair_slot_t *
pair_find(const velo_ast_import_index_t *ix, uint32_t key)
{
    for (size_t s = pair_home(ix, key);; s = (s + 1) & (ix->nslots - 1)) {
        const pair_slot_t *p = &ix->slots[s];
        if (p->count == 0 || p->key == key) {
            return p->count == 0 ? NULL : p;
        }
    }
}

typedef struct {
    uint32_t key;
    uint32_t at; /* item position: keeps the program's import order */
    const velo_ast_node_t *imp;
} import_row_t;

static int
import_row_cmp(const void *a, const void *b)
{
    const import_row_t *x = a;
    const import_row_t *y = b;
    if (x->key != y->key) {
        return x->key < y->key ? -1 : 1;
    }
    return x->at < y->at ? -1 : x->at > y->at;
}

static void
import_index_free(velo_ast_import_index_t *ix)
{
    free((void *)ix->imps);
    free(ix->slots);
    free(ix);
}

velo_ast_import_index_t *
velo_ast_import_scope_begin(const velo_ast_node_t *program)
{
    if (program == NULL) {
        return NULL;
    }
    for (const velo_ast_import_index_t *o = tl_import_index; o != NULL;
         o = o->prev) {
        if (o->program == program) {
            return NULL;
        }
    }
    size_t n = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        n += program->items.items[i]->kind == VELO_AST_IMPORT;
    }
    velo_ast_import_index_t *ix = calloc(1, sizeof *ix);
    import_row_t *rows = calloc(n > 0 ? n : 1, sizeof *rows);
    if (ix != NULL) {
        ix->nslots = 16;
        while (ix->nslots < n * 2) {
            ix->nslots *= 2;
        }
        ix->imps =
            (const velo_ast_node_t **)calloc(n > 0 ? n : 1, sizeof *ix->imps);
        ix->slots = calloc(ix->nslots, sizeof *ix->slots);
    }
    if (ix == NULL || rows == NULL || ix->imps == NULL || ix->slots == NULL) {
        free(rows);
        if (ix != NULL) {
            import_index_free(ix);
        }
        return NULL;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT) {
            rows[ix->nimps++] = (import_row_t){
                pair_key(imp->mod_id, imp->import_from), (uint32_t)i, imp};
        }
    }
    qsort(rows, ix->nimps, sizeof *rows, import_row_cmp);
    for (size_t i = 0; i < ix->nimps; i++) {
        ix->imps[i] = rows[i].imp;
        uint32_t key = rows[i].key;
        size_t s = pair_home(ix, key);
        while (ix->slots[s].count != 0 && ix->slots[s].key != key) {
            s = (s + 1) & (ix->nslots - 1);
        }
        if (ix->slots[s].count++ == 0) {
            ix->slots[s].key = key;
            ix->slots[s].start = (uint32_t)i;
        }
    }
    free(rows);
    ix->program = program;
    ix->prev = tl_import_index;
    tl_import_index = ix;
    return ix;
}

#ifndef NDEBUG
/* Does @p ix still hold exactly @p ix->program's IMPORT items? */
static bool
import_index_exact(const velo_ast_import_index_t *ix)
{
    const velo_ast_node_t *program = ix->program;
    size_t n = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind != VELO_AST_IMPORT) {
            continue;
        }
        n++;
        const pair_slot_t *p =
            pair_find(ix, pair_key(imp->mod_id, imp->import_from));
        bool found = false;
        for (uint32_t k = 0; p != NULL && k < p->count && !found; k++) {
            found = ix->imps[p->start + k] == imp;
        }
        if (!found) {
            return false;
        }
    }
    return n == ix->nimps;
}
#endif

void
velo_ast_import_scope_end(velo_ast_import_index_t *ix)
{
    if (ix == NULL) {
        return;
    }
    assert(tl_import_index == ix && "import scopes nest");
    /* DEBUG CROSS-CHECK: no IMPORT item came or went inside the scope. */
    assert(import_index_exact(ix));
    tl_import_index = ix->prev;
    import_index_free(ix);
}

bool
velo_ast_import_scope_pair(const velo_ast_node_t *program, uint16_t from_mod,
                           uint16_t import_from,
                           const velo_ast_node_t *const **imps, size_t *n)
{
    const velo_ast_import_index_t *ix = tl_import_index;
    while (ix != NULL && ix->program != program) {
        ix = ix->prev;
    }
    if (ix == NULL) {
        return false;
    }
    const pair_slot_t *p = pair_find(ix, pair_key(from_mod, import_from));
    *imps = p != NULL ? ix->imps + p->start : NULL;
    *n = p != NULL ? p->count : 0;
    return true;
}
