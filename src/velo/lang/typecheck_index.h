/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_index.h
 * @brief Checker seam: the lookup indexes of tc_t (name index, import alias
 * rows, pointer-keyed row map), implemented in typecheck_types_lookup.c.
 * Map of the checker seam: typecheck_internal.h.
 */

#ifndef VELO_LANG_TYPECHECK_INDEX_H
#define VELO_LANG_TYPECHECK_INDEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A name -> table-row index: the lookups that resolve a
 * struct or a task by name (struct_lookup, sig_lookup, ...) would scan every
 * declaration: O(N) per lookup for a program of N declarations, an O(N^2)
 * front end (measured: bodies, synth, sigs, compile roughly
 * quadrupled per doubling of N). This is a chained hash table keyed by the
 * name a row is looked up under (a declaration's REAL name; for `alias_idx`,
 * the alias), one entry per row of the table it indexes, in row
 * order; the newest entry heads its bucket, so a rollback (tc_nameidx_pop) is
 * a pop. It only NARROWS the candidates: velo_ast_reachable_as still decides
 * each one, so the import-scope rule stays the ONE copy in ast.c. */
typedef struct tc_nameidx {
    int *head;       /**< nbuckets bucket heads: newest row index, -1 empty */
    int *next;       /**< per row: the next-older row in its bucket, -1 */
    uint32_t *hash;  /**< per row: the hash of the row's real name */
    size_t nbuckets; /**< a power of two; 0 until the first add */
    int cap;         /**< allocated rows of next / hash */
    int n;           /**< rows indexed */
} tc_nameidx_t;

/* A pointer -> row-index map (open addressing; a pointer-keyed twin of
 * tc_nameidx_t) for the lookups that find a table row BY DECLARATION IDENTITY
 * (sig_of_decl, method_ret_type, the derived-pair chains). A row is only a
 * CANDIDATE: the reader checks the table's row still names the key, so a
 * rolled-back row leaves a harmless stale entry. */
typedef struct tc_ptrmap {
    uintptr_t *key; /**< cap slots: the key's address, 0 = empty */
    int *val;       /**< per slot: the row index */
    size_t cap;     /**< a power of two; 0 until the first put */
    size_t n;       /**< slots in use */
} tc_ptrmap_t;

/* One `from X import real as alias` row (an IMPORT item's named member with an
 * alias), written by module @c mod: a lookup of @c alias from @c mod is a
 * lookup of the declaration named @c real. Only a candidate generator --
 * velo_ast_reachable_as decides. */
typedef struct tc_alias {
    uint16_t mod;
    const char *alias;
    uint32_t alias_len;
    const char *real;
    uint32_t real_len;
} tc_alias_t;

/* The name indexes, in typecheck_types_lookup.c. tc_nameidx_add appends
 * the NEXT table row (its index is idx->n); tc_nameidx_pop removes the last
 * (the rollback of a failed append); tc_nameidx_free releases it.
 * tc_aliases_build reads the program's `from X import y as z` rows once.
 * False = out of memory. */
bool tc_nameidx_add(tc_nameidx_t *idx, const char *name, uint32_t len);
void tc_nameidx_pop(tc_nameidx_t *idx);
void tc_nameidx_free(tc_nameidx_t *idx);
/* The next row of @p idx after row @p i (-1: from the newest) whose name
 * hashes like @p name, or -1: a candidate its caller confirms by name. */
int tc_nameidx_next(const tc_nameidx_t *idx, int i, const char *name,
                    uint32_t len);
/* tc_ptrmap_t: get = the stored row or -1; put overwrites; free releases.
 * put is false on out of memory. */
int tc_ptrmap_get(const tc_ptrmap_t *m, const void *key);
bool tc_ptrmap_put(tc_ptrmap_t *m, const void *key, int val);
void tc_ptrmap_free(tc_ptrmap_t *m);

#endif /* VELO_LANG_TYPECHECK_INDEX_H */
