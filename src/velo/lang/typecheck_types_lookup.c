/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_types_lookup.c
 * @brief Checker: the declaration name index and every declaration lookup.
 *
 * The per-checker name index and its rows counter, and the struct / signature
 * / const / enum / module / protocol / sum / refinement lookups (plain and
 * module-qualified) with the minted constructor-task lexemes.
 */

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"        /* velo_ast_fold_int (const_int_index) */
#include "velo/lang/ast_module.h" /* the module-path head, C path */
#include "velo/lang/mangle.h"    /* the joint a mono clone's name is built on */
#include "velo/lang/typecheck.h" /* the public dtype helpers */
#include "velo/lang/typecheck_internal.h"

/* ---- the name indexes -------------------------------------- */

static uint32_t
name_hash(const char *name, uint32_t len)
{
    uint32_t h = 2166136261u; /* FNV-1a */
    for (uint32_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)name[i]) * 16777619u;
    }
    return h;
}

/* Re-thread every row into a table of @p nbuckets buckets, oldest first, so
 * the newest row heads its bucket again. */
static bool
nameidx_rehash(tc_nameidx_t *x, size_t nbuckets)
{
    int *head = malloc(nbuckets * sizeof *head);
    if (head == NULL) {
        return false;
    }
    for (size_t b = 0; b < nbuckets; b++) {
        head[b] = -1;
    }
    for (int e = 0; e < x->n; e++) {
        size_t b = x->hash[e] & (nbuckets - 1);
        x->next[e] = head[b];
        head[b] = e;
    }
    free(x->head);
    x->head = head;
    x->nbuckets = nbuckets;
    return true;
}

bool
tc_nameidx_add(tc_nameidx_t *x, const char *name, uint32_t len)
{
    if (x->n == x->cap) {
        int ncap = x->cap == 0 ? 64 : x->cap * 2;
        int *next = realloc(x->next, (size_t)ncap * sizeof *next);
        if (next == NULL) {
            return false;
        }
        x->next = next;
        uint32_t *hash = realloc(x->hash, (size_t)ncap * sizeof *hash);
        if (hash == NULL) {
            return false;
        }
        x->hash = hash;
        x->cap = ncap;
    }
    if ((size_t)x->n * 2 >= x->nbuckets &&
        !nameidx_rehash(x, x->nbuckets == 0 ? 128 : x->nbuckets * 2)) {
        return false;
    }
    int e = x->n;
    x->hash[e] = name_hash(name, len);
    size_t b = x->hash[e] & (x->nbuckets - 1);
    x->next[e] = x->head[b];
    x->head[b] = e;
    x->n++;
    return true;
}

void
tc_nameidx_pop(tc_nameidx_t *x)
{
    assert(x->n > 0);
    int e = x->n - 1;
    size_t b = x->hash[e] & (x->nbuckets - 1);
    assert(x->head[b] == e && "the newest row heads its bucket");
    x->head[b] = x->next[e];
    x->n--;
}

void
tc_nameidx_free(tc_nameidx_t *x)
{
    free(x->head);
    free(x->next);
    free(x->hash);
    *x = (tc_nameidx_t){0};
}

static size_t
ptrmap_slot(uintptr_t h, size_t cap)
{
    h ^= h >> 17;
    h *= (uintptr_t)0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
    return (size_t)h & (cap - 1);
}

int
tc_ptrmap_get(const tc_ptrmap_t *m, const void *key)
{
    uintptr_t k = (uintptr_t)key;
    if (m->cap == 0 || k == 0) {
        return -1;
    }
    for (size_t s = ptrmap_slot(k, m->cap); m->key[s] != 0;
         s = (s + 1) & (m->cap - 1)) {
        if (m->key[s] == k) {
            return m->val[s];
        }
    }
    return -1;
}

bool
tc_ptrmap_put(tc_ptrmap_t *m, const void *key, int val)
{
    uintptr_t k = (uintptr_t)key;
    assert(k != 0);
    if (m->cap == 0 || (m->n + 1) * 2 > m->cap) {
        size_t cap = m->cap == 0 ? 64 : m->cap * 2;
        uintptr_t *keys = calloc(cap, sizeof *keys);
        int *vals = malloc(cap * sizeof *vals);
        if (keys == NULL || vals == NULL) {
            free(keys);
            free(vals);
            return false;
        }
        for (size_t i = 0; i < m->cap; i++) {
            if (m->key[i] != 0) {
                size_t s = ptrmap_slot(m->key[i], cap);
                while (keys[s] != 0) {
                    s = (s + 1) & (cap - 1);
                }
                keys[s] = m->key[i];
                vals[s] = m->val[i];
            }
        }
        free(m->key);
        free(m->val);
        m->key = keys;
        m->val = vals;
        m->cap = cap;
    }
    size_t s = ptrmap_slot(k, m->cap);
    while (m->key[s] != 0 && m->key[s] != k) {
        s = (s + 1) & (m->cap - 1);
    }
    if (m->key[s] == 0) {
        m->key[s] = k;
        m->n++;
    }
    m->val[s] = val;
    return true;
}

void
tc_ptrmap_free(tc_ptrmap_t *m)
{
    free(m->key);
    free(m->val);
    *m = (tc_ptrmap_t){0};
}

bool
tc_aliases_build(tc_t *tc)
{
    const velo_ast_node_t *prog = tc->program;
    size_t n = 0;
    size_t nimp = 0;
    for (size_t i = 0; prog != NULL && i < prog->items.count; i++) {
        const velo_ast_node_t *imp = prog->items.items[i];
        if (imp->kind != VELO_AST_IMPORT) {
            continue;
        }
        nimp++;
        if (imp->flag) {
            continue;
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            n += imp->items.items[k]->a != NULL;
        }
    }
    if (nimp > 0) {
        const velo_ast_node_t **imps =
            (const velo_ast_node_t **)malloc(nimp * sizeof *imps);
        if (imps == NULL) {
            return false;
        }
        size_t j = 0;
        for (size_t i = 0; i < prog->items.count; i++) {
            if (prog->items.items[i]->kind == VELO_AST_IMPORT) {
                imps[j++] = prog->items.items[i];
            }
        }
        tc->imports = imps;
        tc->nimports = j;
    }
    if (n == 0) {
        return true;
    }
    tc_alias_t *rows = malloc(n * sizeof *rows);
    if (rows == NULL) {
        return false;
    }
    size_t m = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *imp = prog->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || imp->flag) {
            continue;
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            if (nm->a != NULL) {
                rows[m++] = (tc_alias_t){.mod = imp->mod_id,
                                         .alias = nm->a->text,
                                         .alias_len = nm->a->text_len,
                                         .real = nm->text,
                                         .real_len = nm->text_len};
            }
        }
    }
    tc->aliases = rows;
    tc->naliases = m;
    for (size_t i = 0; i < m; i++) {
        if (!tc_nameidx_add(&tc->alias_idx, rows[i].alias, rows[i].alias_len)) {
            return false;
        }
    }
    return true;
}

bool
tc_items_idx_sync(tc_t *tc)
{
    const velo_ast_node_t *prog = tc->program;
    tc_nameidx_t *x = &tc->item_idx;
    assert(prog == NULL || (size_t)x->n <= prog->items.count);
    for (size_t i = (size_t)x->n; prog != NULL && i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (!tc_nameidx_add(x, d->text != NULL ? d->text : "",
                            d->text != NULL ? d->text_len : 0)) {
            return false;
        }
    }
    return true;
}

int
tc_nameidx_next(const tc_nameidx_t *x, int i, const char *name, uint32_t len)
{
    if (x->nbuckets == 0) {
        return -1;
    }
    uint32_t h = name_hash(name, len);
    for (int e = i < 0 ? x->head[h & (x->nbuckets - 1)] : x->next[i]; e >= 0;
         e = x->next[e]) {
        if (x->hash[e] == h) {
            return e;
        }
    }
    return -1;
}

int
tc_items_idx_next(const tc_t *tc, int i, const char *name, uint32_t len)
{
    const tc_nameidx_t *x = &tc->item_idx;
    if (x->nbuckets == 0) {
        return -1;
    }
    uint32_t h = name_hash(name, len);
    for (int e = i < 0 ? x->head[h & (x->nbuckets - 1)] : x->next[i]; e >= 0;
         e = x->next[e]) {
        const velo_ast_node_t *d = tc->program->items.items[e];
        if (x->hash[e] == h && d->text != NULL && d->text_len == len &&
            memcmp(d->text, name, len) == 0) {
            return e;
        }
    }
    return -1;
}

/* The next row of `aliases` whose alias is spelled @p name (hash @p h),
 * walking its chain of the alias index past row @p i (-1 = from the chain's
 * head, newest row first), or -1. */
static int
alias_next(const tc_t *tc, int i, uint32_t h, const char *name, uint32_t len)
{
    const tc_nameidx_t *x = &tc->alias_idx;
    if (x->nbuckets == 0) {
        return -1;
    }
    for (int e = i < 0 ? x->head[h & (x->nbuckets - 1)] : x->next[i]; e >= 0;
         e = x->next[e]) {
        const tc_alias_t *a = &tc->aliases[e];
        if (x->hash[e] == h && a->alias_len == len &&
            memcmp(a->alias, name, len) == 0) {
            return e;
        }
    }
    return -1;
}

/* The declaration of row @p i of the table an index covers. */
typedef const velo_ast_node_t *(*decl_at_fn)(const tc_t *tc, int i);

static const velo_ast_node_t *
struct_decl_at(const tc_t *tc, int i)
{
    return tc->structs[i];
}

static const velo_ast_node_t *
sig_decl_at(const tc_t *tc, int i)
{
    return tc->sigs[i]->decl;
}

static const velo_ast_node_t *
protocol_decl_at(const tc_t *tc, int i)
{
    return tc->protocols[i];
}

static const velo_ast_node_t *
enum_decl_at(const tc_t *tc, int i)
{
    return tc->enums[i];
}

static const velo_ast_node_t *
sum_decl_at(const tc_t *tc, int i)
{
    return tc->sums[i];
}

static const velo_ast_node_t *
refine_decl_at(const tc_t *tc, int i)
{
    return tc->refines[i];
}

static const velo_ast_node_t *
const_decl_at(const tc_t *tc, int i)
{
    return tc->consts[i];
}

/* The lowest row of @p x whose declaration's REAL name is @p real and which
 * @p reach accepts, folded into @p best (-1 for none yet). */
/* Rows the name index has examined, over the process: the
 * deterministic half of the scaling pin -- a lookup that scanned the table
 * would examine every row. */
static _Atomic size_t g_nameidx_rows_examined;

size_t
velo_lang_typecheck_nameidx_rows_examined(void)
{
    return atomic_load_explicit(&g_nameidx_rows_examined, memory_order_relaxed);
}

static int
nameidx_probe(const tc_t *tc, const tc_nameidx_t *x, decl_at_fn at,
              const char *real, uint32_t rlen, const char *name, uint32_t len,
              bool scoped, int best)
{
    if (x->nbuckets == 0) {
        return best;
    }
    uint32_t h = name_hash(real, rlen);
    for (int e = x->head[h & (x->nbuckets - 1)]; e >= 0; e = x->next[e]) {
        atomic_fetch_add_explicit(&g_nameidx_rows_examined, 1,
                                  memory_order_relaxed);
        if (x->hash[e] != h || (best >= 0 && e > best)) {
            continue;
        }
        const velo_ast_node_t *d = at(tc, e);
        if (d->text_len != rlen || memcmp(d->text, real, rlen) != 0) {
            continue;
        }
        if (!scoped ||
            velo_ast_reachable_as(tc->program, tc->cur_mod, d, name, len)) {
            best = e;
        }
    }
    return best;
}

/* The lowest row a lookup of @p name resolves to, or -1. @p scoped = false is
 * the scope-ignoring question (the *_any lookups: a flat symbol-space name);
 * true asks velo_ast_reachable_as from the module being checked, which also
 * lets an ALIAS written by that module name a declaration whose real name is
 * different -- the alias rows supply those candidates. */
static int
nameidx_lookup(const tc_t *tc, const tc_nameidx_t *x, decl_at_fn at,
               const char *name, uint32_t len, bool scoped)
{
    int best = nameidx_probe(tc, x, at, name, len, name, len, scoped, -1);
    if (!scoped) {
        return best;
    }
    /* The fold keeps the lowest reachable row, so the order the alias rows
     * are asked in does not matter. */
    uint32_t h = name_hash(name, len);
    for (int i = alias_next(tc, -1, h, name, len); i >= 0;
         i = alias_next(tc, i, h, name, len)) {
        const tc_alias_t *a = &tc->aliases[i];
        if (a->mod == tc->cur_mod) {
            best = nameidx_probe(tc, x, at, a->real, a->real_len, name, len,
                                 scoped, best);
        }
    }
    return best;
}

bool
tc_nameidx_has(const tc_t *tc, tc_decl_table_t table, const char *name,
               uint32_t len, const velo_ast_node_t *except, int mod)
{
    const tc_nameidx_t *idx = NULL;
    decl_at_fn at = NULL;
    switch (table) {
    case TC_TABLE_STRUCTS:
        idx = &tc->struct_idx;
        at = struct_decl_at;
        break;
    case TC_TABLE_SIGS:
        idx = &tc->sig_idx;
        at = sig_decl_at;
        break;
    case TC_TABLE_PROTOCOLS:
        idx = &tc->protocol_idx;
        at = protocol_decl_at;
        break;
    case TC_TABLE_ENUMS:
        idx = &tc->enum_idx;
        at = enum_decl_at;
        break;
    case TC_TABLE_SUMS:
        idx = &tc->sum_idx;
        at = sum_decl_at;
        break;
    case TC_TABLE_REFINES:
        idx = &tc->refine_idx;
        at = refine_decl_at;
        break;
    case TC_TABLE_CONSTS:
        idx = &tc->const_idx;
        at = const_decl_at;
        break;
    }
    if (idx == NULL || idx->nbuckets == 0) {
        return false;
    }
    uint32_t h = name_hash(name, len);
    for (int e = idx->head[h & (idx->nbuckets - 1)]; e >= 0; e = idx->next[e]) {
        if (idx->hash[e] != h) {
            continue;
        }
        const velo_ast_node_t *d = at(tc, e);
        if (d != NULL && d != except && (mod < 0 || (int)d->mod_id == mod) &&
            d->text_len == len && memcmp(d->text, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* DEBUG CROSS-CHECK: in a Debug build the indexed lookups below also run the
 * scan they replaced and assert the index answered the same row. The scan is
 * only run on small tables, so every ordinary test program is checked while a
 * big generated one (the scaling pin) still scales. */
#define TC_IDX_CROSSCHECK_MAX 256

static bool some_alias_is(const tc_t *tc, const char *n, uint32_t len);

#ifndef NDEBUG
/* Every alias row, scanned: the cross-checks' answer independent of
 * alias_idx. */
static bool
some_alias_is_scan(const tc_t *tc, const char *n, uint32_t len)
{
    for (size_t i = 0; i < tc->naliases; i++) {
        const tc_alias_t *a = &tc->aliases[i];
        if (a->alias_len == len && memcmp(a->alias, n, len) == 0) {
            return true;
        }
    }
    return false;
}

/* Can row declaration @p d be reachable as @p name at all? Only under its
 * real name or, when @p aliased (some import alias is spelled @p name),
 * through an alias, so the cross-check asks velo_ast_reachable_as (which
 * scans the imports) of those rows alone and stays the scan's answer at a
 * fraction of its cost. */
static bool
crosscheck_may_reach(const velo_ast_node_t *d, bool aliased, const char *name,
                     uint32_t len)
{
    return aliased || (d->text_len == len && memcmp(d->text, name, len) == 0);
}
#endif

/* The in-scope lookup of @p name over a declaration table of @p n rows that
 * @p x indexes (protocols, enums, sums, refinements, consts): the lowest
 * reachable
 * row's declaration, or NULL. */
static const velo_ast_node_t *
scoped_table_lookup(const tc_t *tc, const tc_nameidx_t *x, decl_at_fn at, int n,
                    const char *name, uint32_t len)
{
    int e = nameidx_lookup(tc, x, at, name, len, true);
#ifndef NDEBUG
    if (!tc->failed && n <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        bool aliased = some_alias_is_scan(tc, name, len);
        for (int i = 0; want < 0 && i < n; i++) {
            if (crosscheck_may_reach(at(tc, i), aliased, name, len) &&
                velo_ast_reachable_as(tc->program, tc->cur_mod, at(tc, i), name,
                                      len)) {
                want = i;
            }
        }
        assert(e == want);
    }
#else
    (void)n;
#endif
    return e >= 0 ? at(tc, e) : NULL;
}

/* Resolve a struct name to its declaration, or NULL. */
const velo_ast_node_t *
struct_lookup_any(const tc_t *tc, const char *name, uint32_t len)
{
    int e =
        nameidx_lookup(tc, &tc->struct_idx, struct_decl_at, name, len, false);
#ifndef NDEBUG
    if (!tc->failed && tc->nstructs <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        for (int i = 0; want < 0 && i < tc->nstructs; i++) {
            if (tc->structs[i]->text_len == len &&
                memcmp(tc->structs[i]->text, name, len) == 0) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->structs[e] : NULL;
}

/* Does any import item alias a declaration to the local name @p n? */
static bool
some_alias_is(const tc_t *tc, const char *n, uint32_t len)
{
    return alias_next(tc, -1, name_hash(n, len), n, len) >= 0;
}

/* A struct reachable under the local name @p n from module @p mod, if
 * @p task is too. */
static const velo_ast_node_t *
clash_in(const tc_t *tc, uint16_t mod, const velo_ast_node_t *task,
         const char *n, uint32_t len)
{
    if (!velo_ast_reachable_as(tc->program, mod, task, n, len)) {
        return NULL;
    }
    for (int i = 0; i < tc->nstructs; i++) {
        if (velo_ast_reachable_as(tc->program, mod, tc->structs[i], n, len)) {
            return tc->structs[i];
        }
    }
    return NULL;
}

/* The import in module @p mod that brings @p task in under the local name
 * @p n, or NULL (the task is @p mod's own). The IMPORT node itself, not its
 * name item: only the IMPORT carries the module a diagnostic's file is read
 * from. */
static const velo_ast_node_t *
import_bringing(const velo_ast_node_t *program, uint16_t mod,
                const velo_ast_node_t *task, const char *n, uint32_t len)
{
    for (size_t i = 0; program != NULL && i < program->items.count; i++) {
        const velo_ast_node_t *imp = program->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || imp->flag || imp->mod_id != mod ||
            imp->import_from != task->mod_id) {
            continue;
        }
        if (imp->items.count == 0) {
            /* `import *` brings the task in under its real name only. */
            if (len == task->text_len && memcmp(n, task->text, len) == 0) {
                return imp;
            }
            continue;
        }
        for (size_t k = 0; k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            const velo_ast_node_t *local = nm->a != NULL ? nm->a : nm;
            if (nm->text_len == task->text_len &&
                memcmp(nm->text, task->text, task->text_len) == 0 &&
                local->text_len == len && memcmp(local->text, n, len) == 0) {
                return imp;
            }
        }
    }
    return NULL;
}

/* A struct sharing the local name @p n with @p task in some module: the
 * task's own, or any module that writes an import. @p clash gets where. */
static const velo_ast_node_t *
clash_under(const tc_t *tc, const velo_ast_node_t *task, const char *n,
            uint32_t len, tc_name_clash_t *clash)
{
    if (struct_lookup_any(tc, n, len) == NULL && !some_alias_is(tc, n, len)) {
        return NULL; /* no struct is reachable under this name anywhere */
    }
    uint16_t mod = task->mod_id;
    const velo_ast_node_t *sd = clash_in(tc, mod, task, n, len);
    for (size_t i = 0; sd == NULL && i < tc->nimports; i++) {
        mod = tc->imports[i]->mod_id;
        sd = clash_in(tc, mod, task, n, len);
    }
    if (sd != NULL && clash != NULL) {
        clash->name = n;
        clash->len = len;
        clash->at = mod == task->mod_id
                        ? NULL
                        : import_bringing(tc->program, mod, task, n, len);
    }
    return sd;
}

/* @ref struct_clashing_task (typecheck_internal.h). Every local name the
 * task is bound under counts: its own, and each `from X import t as n`. */
const velo_ast_node_t *
struct_clashing_task(const tc_t *tc, const velo_ast_node_t *task,
                     tc_name_clash_t *clash)
{
    const velo_ast_node_t *sd =
        clash_under(tc, task, task->text, task->text_len, clash);
    for (size_t i = 0; sd == NULL && i < tc->nimports; i++) {
        const velo_ast_node_t *imp = tc->imports[i];
        /* The synthetic prelude import's aliases hold the reserved run, which
         * no struct name can spell. */
        if (imp->flag || imp->derived || imp->import_from != task->mod_id) {
            continue;
        }
        for (size_t k = 0; sd == NULL && k < imp->items.count; k++) {
            const velo_ast_node_t *nm = imp->items.items[k];
            if (nm->a != NULL && nm->text_len == task->text_len &&
                memcmp(nm->text, task->text, task->text_len) == 0) {
                sd = clash_under(tc, task, nm->a->text, nm->a->text_len, clash);
            }
        }
    }
    return sd;
}

/* In-scope only — see sig_lookup. A struct's METHODS need no filter of their
 * own: they resolve through their receiver (method_lookup walks the struct's
 * own body), never through a global table, so a method is exactly as visible
 * as the struct it hangs on. */
const velo_ast_node_t *
struct_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    int e =
        nameidx_lookup(tc, &tc->struct_idx, struct_decl_at, name, len, true);
#ifndef NDEBUG
    if (!tc->failed && tc->nstructs <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        bool aliased = some_alias_is_scan(tc, name, len);
        for (int i = 0; want < 0 && i < tc->nstructs; i++) {
            if (crosscheck_may_reach(tc->structs[i], aliased, name, len) &&
                velo_ast_reachable_as(tc->program, tc->cur_mod, tc->structs[i],
                                      name, len)) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->structs[e] : NULL;
}

/* A sig by name IGNORING scope: the flat SYMBOL space, for the questions that
 * are not about scope -- monomorphization proving a mangled name unique, for
 * one, since the backends emit one C symbol per name no matter who may call
 * it. */
const tc_sig_t *
sig_lookup_any(const tc_t *tc, const char *name, uint32_t len)
{
    int e = nameidx_lookup(tc, &tc->sig_idx, sig_decl_at, name, len, false);
#ifndef NDEBUG
    if (!tc->failed && tc->nsigs <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        for (int i = 0; want < 0 && i < tc->nsigs; i++) {
            if (tc->sigs[i]->name_len == len &&
                memcmp(tc->sigs[i]->name, name, len) == 0) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->sigs[e] : NULL;
}

/* The same as sig_lookup_any, but only what is IN SCOPE from the module being
 * checked (§import visibility). This is what name resolution uses. Every sig
 * has a decl (build_task_sig sets it; an annotation-derived function type
 * lives in a pool this never scans); velo_ast_reachable_as matches the local
 * name against the decl (its real name OR a `from X import y as z` alias), so
 * sigs[i]->name (the real name) is not compared here. */
const tc_sig_t *
sig_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    int e = nameidx_lookup(tc, &tc->sig_idx, sig_decl_at, name, len, true);
#ifndef NDEBUG
    if (!tc->failed && tc->nsigs <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        bool aliased = some_alias_is_scan(tc, name, len);
        for (int i = 0; want < 0 && i < tc->nsigs; i++) {
            if (crosscheck_may_reach(tc->sigs[i]->decl, aliased, name, len) &&
                velo_ast_reachable_as(tc->program, tc->cur_mod,
                                      tc->sigs[i]->decl, name, len)) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->sigs[e] : NULL;
}

/* True for the structs the front end MONOMORPHIZES: a generic struct that
 * DEFINES METHODS. A method body is checked once per instantiation against its
 * own clone (a node carries ONE rtype, so two instantiations cannot share the
 * body), and the generic original never reaches a backend. A methodless
 * generic struct is deliberately NOT cloned: its fields project per instance
 * through the recorded type's elem/key, a path the backends already lower. */
bool
struct_is_monomorphized(const velo_ast_node_t *sdecl)
{
    return sdecl->kind == VELO_AST_STRUCT_DECL &&
           velo_ast_decl_is_generic(sdecl) && sdecl->b != NULL &&
           sdecl->b->items.count > 0;
}

/* A `const` by name IGNORING scope — only to tell "no such name" apart from
 * "declared elsewhere and not imported" in a diagnostic. Never for resolution.
 */
const velo_ast_node_t *
const_lookup_any(const tc_t *tc, const char *name, uint32_t len)
{
    int e = nameidx_lookup(tc, &tc->const_idx, const_decl_at, name, len, false);
#ifndef NDEBUG
    if (!tc->failed && tc->nconsts <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        for (int i = 0; want < 0 && i < tc->nconsts; i++) {
            if (tc->consts[i]->text_len == len &&
                memcmp(tc->consts[i]->text, name, len) == 0) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->consts[e] : NULL;
}

/* Resolve a `const` name to its declaration (in scope only — see sig_lookup),
 * or NULL. */
const velo_ast_node_t *
const_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    return scoped_table_lookup(tc, &tc->const_idx, const_decl_at, tc->nconsts,
                               name, len);
}

/* Resolve an enum name to its declaration (in scope only — see sig_lookup), or
 * NULL. Its MEMBERS need no filter: they resolve through the enum
 * (enum_member_lookup), so they are exactly as visible as it is. */
const velo_ast_node_t *
enum_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    return scoped_table_lookup(tc, &tc->enum_idx, enum_decl_at, tc->nenums,
                               name, len);
}

/* Is @p name a module the CURRENT module brought in with `import X` (dotted)?
 * Returns that module's id (its declarations' mod_id), or -1.
 *
 * Distinct from the flat imports the six lookups above consult: a dotted import
 * binds NO name into flat scope — it binds the module as a QUALIFIER, reached
 * only as `X.member`. So this scans the flagged IMPORT nodes directly rather
 * than going through velo_ast_visible_from (which deliberately ignores them).
 * The module is visible as a qualifier exactly where its import was written.
 * It reads tc->imports (tc_aliases_build), the program's IMPORT nodes in item
 * order, so a `Name.member` costs O(imports), not O(declarations). */
int
module_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    for (size_t i = 0; i < tc->nimports; i++) {
        const velo_ast_node_t *imp = tc->imports[i];
        if (!imp->flag || imp->mod_id != tc->cur_mod) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen); /* alias, else module name */
        if (qlen == len && memcmp(q, name, len) == 0) {
            return (int)imp->import_from;
        }
    }
    return -1;
}

/* The module a dotted BASE names: @p base is an IDENT naming a module
 * qualifier of the current module that no local hides, else -1. THE ONE COPY
 * of "a local shadows a qualifier": every dotted-member site asks this rather
 * than pairing sym_find with module_lookup itself.
 *
 * A PACKAGE qualifier (`gpu.cuda`, folded into one IDENT by the loader) binds
 * its HEAD `gpu`: a local `gpu` cannot shadow it, because the fold already
 * read `gpu.cuda` as the module before scopes existed, so it is a compile
 * error instead (docs/packages-design.md DEC-PKG-11). */
int
tc_module_base(tc_t *tc, const velo_ast_node_t *base)
{
    if (base == NULL || base->kind != VELO_AST_IDENT) {
        return -1;
    }
    uint32_t head = velo_ast_module_path_head(base->text, base->text_len);
    if (head == 0) {
        return sym_find(tc, base->text, base->text_len) == NULL
                   ? module_lookup(tc, base->text, base->text_len)
                   : -1;
    }
    if (sym_find(tc, base->text, head) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, base,
                "the local '%.*s' hides the package qualifier '%.*s'; rename "
                "the local",
                (int)head, base->text, (int)base->text_len, base->text);
        return -1;
    }
    return module_lookup(tc, base->text, base->text_len);
}

/* The module-name QUALIFIER for module id @p mod, or false when @p mod is the
 * MAIN module (0), which is bare. The checker twin of codegen's mod_import_of +
 * user_name_parts: a module's real name is its import's @c text (the alias is
 * only a source-level qualifier and never mangles), so two modules' same-named
 * members stay distinct once qualified. This is the SOURCE spelling
 * (`gpu.cuda`): it makes a front-end-synthesized annotation round-trip to the
 * right module (type_to_annotation) and reads in prose. A name minted into a
 * C identifier (a clone's name, mangle_type) uses mod_qualifier_c. */
bool
mod_qualifier(const tc_t *tc, uint16_t mod, const char **name, uint32_t *len)
{
    if (mod == 0 || tc->program == NULL) {
        return false;
    }
    for (size_t i = 0; i < tc->program->items.count; i++) {
        const velo_ast_node_t *imp = tc->program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && imp->import_from == mod) {
            *name = imp->text;
            *len = imp->text_len;
            return true;
        }
    }
    return false;
}

/* mod_qualifier's C spelling (`gpu___P___cuda` for a package path), for a
 * name minted into a C identifier: a clone's name, a type's mangle. */
bool
mod_qualifier_c(const tc_t *tc, uint16_t mod, const char **name, uint32_t *len)
{
    if (mod == 0 || tc->program == NULL) {
        return false;
    }
    for (size_t i = 0; i < tc->program->items.count; i++) {
        const velo_ast_node_t *imp = tc->program->items.items[i];
        if (imp->kind == VELO_AST_IMPORT && imp->import_from == mod) {
            velo_ast_import_c_path(imp, name, len);
            return true;
        }
    }
    return false;
}

/* The lowest row of @p idx (rows read through @p at) declared in module
 * @p mod and named @p name, or -1: a module member, flat in its module. */
static int
nameidx_lowest_in_mod(const tc_t *tc, const tc_nameidx_t *idx, decl_at_fn at,
                      int mod, const char *name, uint32_t len)
{
    if (idx->nbuckets == 0) {
        return -1;
    }
    int best = -1;
    uint32_t h = name_hash(name, len);
    for (int e = idx->head[h & (idx->nbuckets - 1)]; e >= 0; e = idx->next[e]) {
        const velo_ast_node_t *d = idx->hash[e] == h ? at(tc, e) : NULL;
        if (d != NULL && d->mod_id == mod && d->text_len == len &&
            memcmp(d->text, name, len) == 0 && (best < 0 || e < best)) {
            best = e;
        }
    }
    return best;
}

/* A declaration of the given kind named @p name in a SPECIFIC module @p mod —
 * how a dotted access `X.member` resolves. Not scope-filtered: the dotted path
 * IS the authorization, and the member is not flat-visible (that is the point).
 * Filtered by mod_id instead, so two modules' same-named members stay distinct.
 */
const velo_ast_node_t *
module_member_const(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    int e = nameidx_lowest_in_mod(tc, &tc->const_idx, const_decl_at, mod, name,
                                  len);
#ifndef NDEBUG
    if (!tc->failed && tc->nconsts <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        for (int i = 0; want < 0 && i < tc->nconsts; i++) {
            const velo_ast_node_t *d = tc->consts[i];
            if (d->mod_id == mod && d->text_len == len &&
                memcmp(d->text, name, len) == 0) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->consts[e] : NULL;
}

const tc_sig_t *
module_member_sig(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    int e =
        nameidx_lowest_in_mod(tc, &tc->sig_idx, sig_decl_at, mod, name, len);
#ifndef NDEBUG
    if (!tc->failed && tc->nsigs <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        for (int i = 0; want < 0 && i < tc->nsigs; i++) {
            if (tc->sigs[i]->decl != NULL && tc->sigs[i]->decl->mod_id == mod &&
                tc->sigs[i]->name_len == len &&
                memcmp(tc->sigs[i]->name, name, len) == 0) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->sigs[e] : NULL;
}

const velo_ast_node_t *
module_member_struct(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    int e = nameidx_lowest_in_mod(tc, &tc->struct_idx, struct_decl_at, mod,
                                  name, len);
#ifndef NDEBUG
    if (!tc->failed && tc->nstructs <= TC_IDX_CROSSCHECK_MAX) {
        int want = -1;
        for (int i = 0; want < 0 && i < tc->nstructs; i++) {
            const velo_ast_node_t *d = tc->structs[i];
            if (d->mod_id == mod && d->text_len == len &&
                memcmp(d->text, name, len) == 0) {
                want = i;
            }
        }
        assert(e == want);
    }
#endif
    return e >= 0 ? tc->structs[e] : NULL;
}

/* Resolve a struct PATTERN's spelled name (bare `Name` or dotted
 * `mod.Name`) to its declaration — MIRRORING the resolution
 * check_pattern's VELO_AST_PAT_STRUCT case performs (module_lookup +
 * module_member_struct for the dotted form, struct_lookup for a bare one),
 * not sharing it: check_pattern keeps its own copy because it also raises
 * diagnostics this one must not (it runs BEFORE check_pattern ever touches
 * the arm — the error-union match-exhaustiveness pre-check —
 * so the real "unknown struct" error stays check_pattern's to raise, once,
 * when it performs this same resolution for real; this one answers NULL
 * silently instead). The two must be kept in step by hand if either
 * changes. Named `tc_` (not the bare `pattern_struct_decl` codegen.c's gate
 * exports, a different TU with different inputs) so the two are
 * grep-distinguishable despite sharing a shape and a purpose.
 *
 * The question this answers is IDENTITY, not lexeme: resolving the same way
 * check_pattern does rather than comparing a pattern's literal text against
 * a variant's silently fails for an ALIAS-imported variant name — the exact
 * bug class this is about: `case Alpha(msg):` where 'Alpha' is
 * `from errs import EA as Alpha` must be recognized as the variant 'EA',
 * never compared as the text 'Alpha'. */
const velo_ast_node_t *
tc_pattern_struct_decl(const tc_t *tc, const velo_ast_node_t *pt)
{
    if (pt->a != NULL) {
        int pmod = module_lookup(tc, pt->a->text, pt->a->text_len);
        if (pmod < 0 || (velo_ast_name_is_private(pt->text, pt->text_len) &&
                         !velo_ast_private_reaches(tc->program, (uint16_t)pmod,
                                                   tc->cur_mod))) {
            return NULL;
        }
        return module_member_struct(tc, pmod, pt->text, pt->text_len);
    }
    return struct_lookup(tc, pt->text, pt->text_len);
}

const velo_ast_node_t *
module_member_enum(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    for (int i = 0; i < tc->nenums; i++) {
        const velo_ast_node_t *d = tc->enums[i];
        if (d->mod_id == mod && d->text_len == len &&
            memcmp(d->text, name, len) == 0) {
            return d;
        }
    }
    return NULL;
}

const velo_ast_node_t *
module_member_protocol(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    for (int i = 0; i < tc->nprotocols; i++) {
        const velo_ast_node_t *d = tc->protocols[i];
        if (d->mod_id == mod && d->text_len == len &&
            memcmp(d->text, name, len) == 0) {
            return d;
        }
    }
    return NULL;
}

const velo_ast_node_t *
module_member_sum(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    for (int i = 0; i < tc->nsums; i++) {
        const velo_ast_node_t *d = tc->sums[i];
        if (d->mod_id == mod && d->text_len == len &&
            memcmp(d->text, name, len) == 0) {
            return d;
        }
    }
    return NULL;
}

/* Find enum @p edecl's member named @p name (an IDENT node whose ival holds the
 * value), or NULL. Shared shape with the backends' resolution. */
const velo_ast_node_t *
enum_member_lookup(const velo_ast_node_t *edecl, const char *name, uint32_t len)
{
    for (size_t i = 0; i < edecl->items.count; i++) {
        const velo_ast_node_t *m = edecl->items.items[i];
        if (m->text_len == len && memcmp(m->text, name, len) == 0) {
            return m;
        }
    }
    return NULL;
}

/* Resolve a protocol name to its declaration (in scope only), or NULL. */
const velo_ast_node_t *
protocol_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    return scoped_table_lookup(tc, &tc->protocol_idx, protocol_decl_at,
                               tc->nprotocols, name, len);
}

/* Resolve a sum-type name to its declaration (in scope only), or NULL. */
const velo_ast_node_t *
sum_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    return scoped_table_lookup(tc, &tc->sum_idx, sum_decl_at, tc->nsums, name,
                               len);
}

/* Resolve a refinement-type name to its declaration (in scope only), or NULL.
 * The sum-lookup twin; see refines[] for why they are separate arrays. */
const velo_ast_node_t *
refine_lookup(const tc_t *tc, const char *name, uint32_t len)
{
    return scoped_table_lookup(tc, &tc->refine_idx, refine_decl_at,
                               tc->nrefines, name, len);
}

/* The by-module-id twin of refine_lookup, for a dotted `mod.Pos`. */
const velo_ast_node_t *
module_member_refine(const tc_t *tc, int mod, const char *name, uint32_t len)
{
    for (int i = 0; i < tc->nrefines; i++) {
        const velo_ast_node_t *d = tc->refines[i];
        if (d->mod_id == mod && d->text_len == len &&
            memcmp(d->text, name, len) == 0) {
            return d;
        }
    }
    return NULL;
}

/* The minted lexeme for a task the checker DERIVES from declaration @p decl to
 * play @p role — `<decl>___I___<role><module id>`, program-owned. NULL on OOM.
 *
 * THE MODULE ID IS PART OF THE NAME, and this is the one place that fact is
 * implemented. A derived task is reachable from EVERY module by its flat name
 * (velo_ast_reachable_as — the one visibility rule the checker and both
 * backends share), so the flat name has to be unique across modules. Two
 * modules may each declare a `Pos` or a `Color`; without the id they mint ONE
 * symbol, the second synthesis finds the first in the signature table and
 * returns "already there", and both modules resolve to one task.
 *
 * BOTH WAYS THAT GOES WRONG HAVE BEEN SEEN. For `@derive[name]` it was a
 * compile error naming one type twice ("argument 'v' of 'Color___I___name'
 * expects Color, got Color"); for the refinement constructor it would have
 * been silent — one module's `Pos.of` testing the other's predicate.
 *
 * THIS HELPER EXISTS BECAUSE THE SECOND CASE WAS WRITTEN CORRECTLY AND THE
 * FIRST WAS NOT. They were the same fifteen lines two thousand lines apart,
 * and nothing tied them together, so the older one simply stayed wrong until
 * the newer one's author went looking. A third family copied from whichever
 * one a cursor lands on is the same bug again.
 *
 * The `___I___` joint is lexer-unforgeable (the lexer rejects any identifier
 * containing `___`), so no user name can collide with a minted one. The id is
 * appended BARE (`of0`, not `of_0`): the joint already fences the declaration
 * name, and every role is all-alpha, so there is nothing to separate.
 *
 * SIZED FROM THE NAME rather than a fixed buffer. With a `char[256]` a long
 * declaration name overflowed and every caller reported "out of memory" — a
 * different failure wearing the wrong message (measured: a 301-character
 * `@derive[name]` enum failed with `error: out of memory`). The only failure
 * left is a real allocation failure. */
const char *
derived_task_lex(tc_t *tc, const velo_ast_node_t *decl, const char *role)
{
    size_t cap = (size_t)decl->text_len + VELO_MANGLE_JOINT_INTERNAL_LEN +
                 strlen(role) + 16;
    char *buf = (char *)malloc(cap);
    if (buf == NULL) {
        return NULL;
    }
    int n = velo_mangle_derived_task(buf, cap, decl->text, decl->text_len,
                                     decl->mod_id, role);
    const char *owned =
        n > 0 && n < (int)cap
            ? velo_ast_own_text((velo_ast_node_t *)tc->program, buf, (size_t)n)
            : NULL;
    free(buf);
    return owned;
}

/* The `.of` CONSTRUCTOR task's minted lexeme for refinement @p ref.
 *
 * A one-line wrapper rather than a bare derived_task_lex call at each site,
 * and deliberately: the mint and the call-site rewrite must agree on the ROLE
 * as well as the shape, and a role spelled at two call sites is a typo away
 * from the very collision the helper exists to prevent. One family, one
 * spelling of its role. */
const char *
refine_of_task_lex(tc_t *tc, const velo_ast_node_t *ref)
{
    return derived_task_lex(tc, ref, "of");
}

/* A struct's INVARIANT predicate, or NULL if it declares none.
 *
 * ONE ACCESSOR, because the clause rides a slot — a STRUCT_DECL's otherwise
 * unused `a` — and a hand-written `sd->a->b` at each of the dozen sites that
 * ask would be a dozen chances to forget the kind test. NULL-safe in @p sd so
 * a caller holding an unresolved declaration can ask without a guard. */
const velo_ast_node_t *
struct_invariant(const velo_ast_node_t *sd)
{
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || sd->a == NULL ||
        sd->a->kind != VELO_AST_INVARIANT) {
        return NULL;
    }
    return sd->a->b;
}

/* The invariant CONSTRUCTOR task's minted lexeme for struct @p sd — the twin
 * of refine_of_task_lex, and one wrapper for the same reason: the mint and the
 * call-site rewrite must agree on the ROLE as well as the shape. The role is
 * `new`, distinct from the refinement family's `of`, so the two families
 * cannot collide even before declared_kind_of forbids the shared name. */
const char *
invariant_ctor_task_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "new");
}

/* Is there room in the constructor table for @p need more entries?
 *
 * A RUNTIME GUARD, not an assert alone, and the park-count lesson is why: an
 * assert compiles out under NDEBUG, and the overflow this bounds is a WRITE
 * past the allocation — a heap-buffer-overflow in Release where Debug merely
 * aborts (both measured, on `struct Base` with two derivations). ASSERT FIRST
 * on the saved predicate and report after it; written the other way round the
 * assert is dead, because tc_fail latches and the caller reads the failure.
 *
 * Called BEFORE anything is allocated or appended, which is the only place it
 * can be: after program_append the declaration is already linked and owned by
 * the program's pool, so a bail-out there would have to free something the
 * pool will free again.
 *
 * @p need is the caller's WHOLE worst case, not the entries it writes itself.
 * The check is per CALL, and a function that mints through a nested helper has
 * that helper's writes land after its own check — so it must reserve for them
 * too, or its last write is unguarded. */
bool
ctor_table_has_room(tc_t *tc, int need, const velo_ast_node_t *at)
{
    const bool room = tc->nrefine_ctors + need <= tc->refine_ctors_cap;
    assert(room && "the constructor table is sized VELO_TC_CTORS_PER_DECL per "
                   "declaration; a family that mints more must raise it");
    if (!room) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at,
                "too many synthesized constructors");
        return false;
    }
    return true;
}

/* @ref tc_refine_ctor_find (typecheck_internal.h). */
int
tc_refine_ctor_find(const tc_t *tc, const void *key, bool by_task)
{
    int i =
        tc_ptrmap_get(by_task ? &tc->refine_by_task : &tc->refine_by_ref, key);
    if (i < 0 || i >= tc->nrefine_ctors) {
        return -1;
    }
    const void *row = by_task ? (const void *)tc->refine_ctors[i].task
                              : (const void *)tc->refine_ctors[i].ref;
    return row == key ? i : -1;
}

bool
tc_refine_ctor_add(tc_t *tc, const velo_ast_node_t *ref,
                   const velo_ast_node_t *task)
{
    assert(tc->nrefine_ctors < tc->refine_ctors_cap);
    int row = tc->nrefine_ctors;
    if ((tc_refine_ctor_find(tc, ref, false) < 0 &&
         !tc_ptrmap_put(&tc->refine_by_ref, ref, row)) ||
        (tc_refine_ctor_find(tc, task, true) < 0 &&
         !tc_ptrmap_put(&tc->refine_by_task, task, row))) {
        return false;
    }
    tc->refine_ctors[row].ref = ref;
    tc->refine_ctors[row].task = task;
    tc->refine_ctors[row].used = false;
    tc->nrefine_ctors++;
    return true;
}

/* THE ARRAY FENCE, AS IT STANDS AFTER THE CROSSING SLICES: an `Array[…]` may be
 * a local, a task parameter, a task return, a STRUCT FIELD, a SPAWN ARGUMENT, a
 * SPAWNED RESULT, the OK HALF of a fallible `T ! E`, a LIST ELEMENT and a DICT
 * VALUE. What is still refused — and every call site below names its own
 * position — is a SET ELEMENT / DICT KEY, a CHANNEL element, a TUPLE POSITION,
 * a GENERIC struct's type argument, a REFINEMENT base and a variadic `*args`
 * element /
 * `**kwargs` value. Reports at @p at (with @p what naming the position) and
 * returns true when it refused.
 *
 * WHAT THE REMAINING POSITIONS HAVE IN COMMON — with ONE that is a different
 * argument entirely, and it is worth keeping the two apart:
 *
 *   - A SET ELEMENT and a DICT KEY are refused for a SEMANTIC reason, not a
 *     copying one. A set dedups and a dict key looks up BY VALUE, through
 *     `__eq__` and `__hash__` from one source (the struct-set rule). An array
 *     has neither, and cannot be given them by this slice: element-wise
 *     equality over a float dtype has the ±0/NaN problem the CT_SET_I64 note
 *     already records, and hashing a mutable block would let a stored key
 *     change out from under its bucket. A raw slot compare would dedup by
 *     IDENTITY, which is exactly what sets here refuse to do. So this one is
 *     not waiting on a copy helper; it is waiting on a decision about array
 *     value-equality.
 *   - The REST (channel element, tuple position, generic type argument,
 *     refinement base, variadic element) are the original argument: a place
 *     where the block would have to travel inside SOMETHING ELSE's copy, and
 *     that copy moves 64-bit slots and single pointers. Each leaves the fence
 *     when a copy site gets an arm of its own — which is how the six admitted
 *     positions left it: `velo_cguser_<S>___I___copy` (a field), the
 * spawn-argument region snapshot, the child's result fulfill (a bare result AND
 * a fallible one's ok half), and the per-element container dups
 *     (`velo_cglist_array_dup`, `velo_cgdict_si_array_dup`,
 *     `velo_cgdict_ii_array_dup`) — plus their VM twins. See the
 *     T3 note in `docs/tensor-design.md` for the residue and why each stays.
 *
 * THIS IS THE DIAGNOSTIC, NOT THE GUARANTEE, and the distinction was learned
 * the expensive way. It is a whitelist of POSITIONS, so it can only refuse a
 * position somebody listed — and the first version listed only ANNOTATIONS and
 * declared signatures, which left every INFERRED container type open: a
 * `return [a]` from a task with no return annotation presented a LIST to the
 * spawn fence, crossed, and heap-use-after-freed (measured under ASan during
 * review; the tuple, dict and comprehension variants all did the same). Four
 * further wrappers had already been found by probing before that — a variadic,
 * a kwargs dict, a generic struct's type argument, a fallible union's ok half.
 * Seven misses is the shape of the mechanism, not of the effort.
 *
 * So the GUARANTEE is still `lang_value_deepcopy`'s ARRAY arm (vm.c) — but it
 * now COPIES rather than refusing, which is the same mechanism turned around:
 * it is keyed on the value reaching a copy rather than on enumerating the
 * routes to one, so a position this function forgot is SAFE (deep-copied)
 * instead of dangling. This function exists so that the programs it still
 * catches get a message naming the position instead of a native decline.
 *
 * A CHECKER refusal, deliberately, not a native gate decline: both backends
 * must refuse identically, and a decline would leave the VM accepting a
 * program the C backend cannot lower. */
bool
array_fence(tc_t *tc, type_t t, const velo_ast_node_t *at, const char *what)
{
    if (t.kind != TY_ARRAY) {
        return false;
    }
    /* The article follows the SPELLING tn() chose — "an Array[…]" at rank 1,
     * "a Tensor[…]" above it — since T4 gave the one kind two names. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "%s %s cannot be %s yet — there it would have to ride another "
            "value's copy, and those move 64-bit slots and single pointers, "
            "not storage blocks. A struct field, a spawn argument, a spawned "
            "result, a fallible '!' ok half, a list element and a dict value "
            "DO cross (gitea #49 T3 / #111, docs/tensor-design.md)",
            t.ndim > 1 ? "a" : "an", tn(t), what);
    return true;
}

/* The two CONVERSION tasks of a derived pair, both keyed
 * on the DERIVED struct because that is what names the pair: `from` copies a
 * base value INTO the derivation (checked), `base` copies a derived value back
 * OUT (infallible). One wrapper each, for the reason the two above have one. */
const char *
invariant_from_task_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "from");
}

const char *
invariant_to_base_task_lex(tc_t *tc, const velo_ast_node_t *sd)
{
    return derived_task_lex(tc, sd, "base");
}

/* Is struct @p sdecl a variant of sum @p sum? Nominal membership by
 * declaration identity, never by spelling: a minted error union's variant
 * carries its decl from the mint (resolved_decl; the sum variant pass runs
 * before a signature can mint one, so named_decl is unset on the first
 * check), a declared sum's from the sum variant pass (named_decl). */
bool
struct_in_sum(const velo_ast_node_t *sum, const velo_ast_node_t *sdecl)
{
    if (sum == NULL || sdecl == NULL) {
        return false;
    }
    bool minted = sum->op == VELO_TOK_KW_ERROR;
    for (size_t i = 0; i < sum->items.count; i++) {
        const velo_ast_node_t *v = sum->items.items[i];
        const velo_ast_node_t *vdecl =
            minted ? v->resolved_decl : v->named_decl;
        /* The mint stamps each variant and a re-check reuses the minted
         * node; the sum variant pass stamps a declared one on every check. */
        assert(vdecl != NULL);
        if (vdecl == sdecl) {
            return true;
        }
    }
    return false;
}
