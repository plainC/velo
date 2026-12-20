/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgdict.h
 * @brief The emitted C's native dicts: the str-keyed velo_cgdict and the
 *        int-keyed velo_cgdict_ii (find / set / get / del / new), the keyed
 *        dict wrappers over the cgkeyed.h probe, their deep copies (the
 *        ptrmap / seen maps a copy walks with), structural equality, and
 *        keys() / values() / get(k, d) / setdefault.
 *
 * cgobj.h includes this header at its end with its other tail headers
 * (cgdictops.h and cgll.h build on these dicts), and this header includes
 * cgobj.h before its own guard, so either one is a complete include. Every
 * allocation goes through velo_cgalloc, so an OOM is the same fatal fault as in
 * the rest of cgobj.h.
 */

#include "velo/lang/cgobj.h" /* first: its tail includes this header back */

#ifndef VELO_LANG_CGDICT_H
#define VELO_LANG_CGDICT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"         /* velo_arena_t */
#include "velo/lang/cgkeyed.h"  /* velo_cgdict_ii, the keyed probe */
#include "velo/lang/cgrt.h"     /* velo_cgfault_kind */
#include "velo/lang/cgstr.h"    /* velo_cgstr */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_KEY_NOT_FOUND */
#include "velo/types.h"         /* velo_error_code_t */

/* THE NATIVE STR-KEYED DICT: a Dict[str|bytes, V]. Its key
 * column is a keyed body of velo/lang/cgkeyed.h -- velo_cgstr * pointers in
 * int64 SLOTS (read one back as `(velo_cgstr *)d->velo__keys[i]`), each key's
 * cached hash and the open-addressing index beside them -- probed with the
 * str-key rules (velo_cgkeyed_str_ops) the VM's str-keyed dicts run: O(1)
 * where it was a linear scan. The same field layout as velo_cgdict_ii, kept a
 * DISTINCT type so a str-keyed dict can never be handed to an int-keyed
 * helper. Every writer goes through velo_cgdict_set (new) or
 * velo_cgdict_copy_entry (the dups), so the hash and index columns stay
 * current. */
typedef struct velo_cgdict {
    int64_t *velo__keys;
    int64_t *velo__values;
    int64_t velo__len;
    int64_t velo__cap;
    int64_t *velo__hashes;
    int64_t *velo__index;
    int64_t velo__index_cap;
} velo_cgdict;

/** The empty Dict[str, …] an allocating dict helper returns after an OOM
 *  latch — see velo_cg_oom_list. */
static velo_cgdict velo_cg_oom_dict = {(int64_t *)0, (int64_t *)0, 0, 0,
                                       (int64_t *)0, (int64_t *)0, 0};

/* A str-keyed dict's key column as a keyed body (by value), and the store
 * back of a (possibly grown) view with its value column -- the
 * velo_cgkeyed_dict_view / _store twins for this distinct type. */
static inline velo_list_i64
velo_cgdict_view(const velo_cgdict *velo__d)
{
    velo_list_i64 velo__k;
    velo__k.velo__items = velo__d->velo__keys;
    velo__k.velo__len = velo__d->velo__len;
    velo__k.velo__cap = velo__d->velo__cap;
    velo__k.velo__hashes = velo__d->velo__hashes;
    velo__k.velo__index = velo__d->velo__index;
    velo__k.velo__index_cap = velo__d->velo__index_cap;
    return velo__k;
}
static inline void
velo_cgdict_store(velo_cgdict *velo__d, const velo_list_i64 *velo__k,
                  const velo_cgkeyed_col *velo__col)
{
    velo__d->velo__keys = velo__k->velo__items;
    velo__d->velo__len = velo__k->velo__len;
    velo__d->velo__cap = velo__k->velo__cap;
    velo__d->velo__hashes = velo__k->velo__hashes;
    velo__d->velo__index = velo__k->velo__index;
    velo__d->velo__index_cap = velo__k->velo__index_cap;
    velo__d->velo__values = (int64_t *)velo__col->velo__base;
}
static inline int64_t
velo_cgdict_find(velo_cgdict *velo__d, velo_cgstr *velo__k)
{
    int64_t velo__at = -1;
    velo_list_i64 velo__kb = velo_cgdict_view(velo__d);
    if (velo_cgkeyed_find(&velo__kb, (int64_t)(uintptr_t)velo__k,
                          velo_cgkeyed_str_ops(),
                          &velo__at) != VELO_CGKEYED_OK) {
        return -1; /* unreachable: the str rules never fault */
    }
    return velo__at;
}
/* d[k] = v: update in place on a hit, append on a miss -- one hash serves
 * both; the value column grows and stays parallel with the key body. */
static inline void
velo_cgdict_set(velo_arena_t *velo__arena, velo_cgdict *velo__d,
                velo_cgstr *velo__k, int64_t velo__v)
{
    int64_t velo__at = -1;
    if (velo__d == &velo_cg_oom_dict) {
        return; /* the shared OOM value is never written — see velo_cg_oom_list
                 */
    }
    velo_list_i64 velo__kb = velo_cgdict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_add(velo__arena, &velo__kb, (int64_t)(uintptr_t)velo__k,
                         velo_cgkeyed_str_ops(), &velo__col, &velo__at);
    velo_cgdict_store(velo__d, &velo__kb, &velo__col);
    /* A hit (or a fresh append) implies a non-empty body, so the value
     * column exists; the NULL test only spells that for the analyzer. */
    if (velo__rc == VELO_CGKEYED_OK && velo__d->velo__values != NULL) {
        velo__d->velo__values[velo__at] = velo__v;
    } else if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
static inline int64_t
velo_cgdict_get(velo_cgdict *velo__d, velo_cgstr *velo__k,
                velo_error_code_t *velo__err)
{
    /* A NULL container is the zero default of an earlier FAULTED read in the
     * same expression (`a[5][0]`: the outer read latched and returned 0);
     * the fault is already latched, first-wins -- never dereference it. */
    if (velo__d == NULL) {
        return 0;
    }
    int64_t velo__at = velo_cgdict_find(velo__d, velo__k);
    if (velo__at < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
        return 0;
    }
    return velo__d->velo__values[velo__at];
}
/* del d[k]: remove the entry, keeping insertion order (the value column moves
 * with the keys); a miss latches "key not found", as d[k] does. Nothing is
 * written on a miss or after an earlier latch, so the shared OOM dict stays
 * untouched. */
static inline void
velo_cgdict_del(velo_cgdict *velo__d, velo_cgstr *velo__k,
                velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return;
    }
    velo_list_i64 velo__kb = velo_cgdict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_remove(&velo__kb, (int64_t)(uintptr_t)velo__k,
                            velo_cgkeyed_str_ops(), &velo__col);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo_cgdict_store(velo__d, &velo__kb, &velo__col);
    } else {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
    }
}
static inline velo_cgdict *
velo_cgdict_new(velo_arena_t *velo__arena, velo_cgstr **velo__keys,
                const int64_t *velo__values, int64_t velo__n)
{
    velo_cgdict *velo__d = velo_cgalloc(velo__arena, sizeof *velo__d);
    if (velo__d == NULL) {
        return &velo_cg_oom_dict;
    }
    velo__d->velo__keys = (int64_t *)0;
    velo__d->velo__values = (int64_t *)0;
    velo__d->velo__len = 0;
    velo__d->velo__cap = 0;
    velo__d->velo__hashes = (int64_t *)0;
    velo__d->velo__index = (int64_t *)0;
    velo__d->velo__index_cap = 0;
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        velo_cgdict_set(velo__arena, velo__d, velo__keys[velo__i],
                        velo__values[velo__i]);
    }
    return velo__d;
}
/* velo_cgdict_ii is defined in velo/lang/cgkeyed.h (a struct-keyed dict's
 * key column is a keyed body). */

/** The empty Dict[int, …] an allocating dict helper returns after an OOM
 *  latch — see velo_cg_oom_list. */
static velo_cgdict_ii velo_cg_oom_dict_ii = {(int64_t *)0, (int64_t *)0, 0, 0,
                                             (int64_t *)0, (int64_t *)0, 0};

/* THE NATIVE INT-KEYED DICT: a Dict[int|bool|enum|char, V]
 * -- and the copy helpers' pointer-keyed `seen` maps -- is the keyed body of
 * velo/lang/cgkeyed.h over its key column, probed with the int-key rules the
 * VM's scalar dicts run (velo_cgkeyed_int_ops): O(1) where it was a linear
 * scan. Every writer goes through velo_cgdict_ii_set (new and dup included),
 * so the hash and index columns stay current. A STRUCT-keyed dict shares the
 * storage but never these: its helpers pass the struct's own ops record. */
static inline int64_t
velo_cgdict_ii_find(velo_cgdict_ii *velo__d, int64_t velo__k)
{
    int64_t velo__at = -1;
    velo_list_i64 velo__kb = velo_cgkeyed_dict_view(velo__d);
    if (velo_cgkeyed_find(&velo__kb, velo__k, velo_cgkeyed_int_ops(),
                          &velo__at) != VELO_CGKEYED_OK) {
        return -1; /* unreachable: the int rules never fault */
    }
    return velo__at;
}
/* THE NATIVE KEYED DICT WRAPPERS -- the set wrappers' twins
 * over a struct-keyed dict's key column (velo_cgkeyed_dict_view), the value
 * column grown and compacted with it. Same fault and OOM contract as the set
 * wrappers above. */
static inline int64_t
velo_cgkeyed_dict_find(velo_cgdict_ii *velo__d, int64_t velo__q,
                       const velo_cgkeyed_ops *velo__o,
                       // uniform latch signature across the emitted runtime
                       // family; siblings write it
                       // NOLINTNEXTLINE(readability-non-const-parameter)
                       velo_error_code_t *velo__err)
{
    int64_t velo__at = -1;
    if (*velo__err != VELO_SUCCESS) {
        return -1;
    }
    velo_list_i64 velo__k = velo_cgkeyed_dict_view(velo__d);
    if (velo_cgkeyed_find(&velo__k, velo__q, velo__o, &velo__at) !=
        VELO_CGKEYED_OK) {
        return -1;
    }
    return velo__at;
}
/* d[k] = v: update in place on a hit, append on a miss -- ONE hash serves
 * both. */
static inline void
velo_cgkeyed_dict_set(velo_arena_t *velo__arena, velo_cgdict_ii *velo__d,
                      int64_t velo__q, int64_t velo__v,
                      const velo_cgkeyed_ops *velo__o,
                      // uniform latch signature across the emitted runtime
                      // family; siblings write it
                      // NOLINTNEXTLINE(readability-non-const-parameter)
                      velo_error_code_t *velo__err)
{
    int64_t velo__at = -1;
    if (*velo__err != VELO_SUCCESS || velo__d == &velo_cg_oom_dict_ii) {
        return; /* the shared OOM value is never written — see
                   velo_cg_oom_list */
    }
    velo_list_i64 velo__k = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_add(velo__arena, &velo__k, velo__q,
                                                velo__o, &velo__col, &velo__at);
    velo_cgkeyed_dict_store(velo__d, &velo__k, &velo__col);
    /* A hit (or a fresh append) implies a non-empty body, so the value
     * column exists; the NULL test only spells that for the analyzer. */
    if (velo__rc == VELO_CGKEYED_OK && velo__d->velo__values != NULL) {
        velo__d->velo__values[velo__at] = velo__v;
    } else if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
/* d[k]: a miss with nothing latched yet faults with the VM's "key not found"
 * (VELO_LANG_FAULT_KEY_NOT_FOUND), never a zero answer. */
static inline int64_t
velo_cgkeyed_dict_get(velo_cgdict_ii *velo__d, int64_t velo__q,
                      const velo_cgkeyed_ops *velo__o,
                      velo_error_code_t *velo__err)
{
    int64_t velo__at =
        velo_cgkeyed_dict_find(velo__d, velo__q, velo__o, velo__err);
    if (velo__at < 0) {
        if (*velo__err == VELO_SUCCESS) {
            velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
        }
        return 0;
    }
    return velo__d->velo__values[velo__at];
}
/* del d[k] on a struct-keyed dict: a miss with nothing latched (a faulted
 * __eq__/__hash__ latched its own) faults "key not found". */
static inline void
velo_cgkeyed_dict_del(velo_cgdict_ii *velo__d, int64_t velo__q,
                      const velo_cgkeyed_ops *velo__o,
                      velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return;
    }
    velo_list_i64 velo__k = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_remove(&velo__k, velo__q, velo__o, &velo__col);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo_cgkeyed_dict_store(velo__d, &velo__k, &velo__col);
    } else if (*velo__err == VELO_SUCCESS) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
    }
}
/* d.get(k, default). */
static inline int64_t
velo_cgkeyed_dict_get_or(velo_cgdict_ii *velo__d, int64_t velo__q,
                         int64_t velo__dflt, const velo_cgkeyed_ops *velo__o,
                         velo_error_code_t *velo__err)
{
    int64_t velo__at =
        velo_cgkeyed_dict_find(velo__d, velo__q, velo__o, velo__err);
    return velo__at < 0 ? velo__dflt : velo__d->velo__values[velo__at];
}
/* d[k] = v: update in place on a hit, append on a miss -- one hash serves
 * both; the value column grows and stays parallel with the key body. */
static inline void
velo_cgdict_ii_set(velo_arena_t *velo__arena, velo_cgdict_ii *velo__d,
                   int64_t velo__k, int64_t velo__v)
{
    int64_t velo__at = -1;
    if (velo__d == &velo_cg_oom_dict_ii) {
        return; /* the shared OOM value is never written — see velo_cg_oom_list
                 */
    }
    velo_list_i64 velo__kb = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_add(velo__arena, &velo__kb, velo__k,
                         velo_cgkeyed_int_ops(), &velo__col, &velo__at);
    velo_cgkeyed_dict_store(velo__d, &velo__kb, &velo__col);
    /* A hit (or a fresh append) implies a non-empty body, so the value
     * column exists; the NULL test only spells that for the analyzer. */
    if (velo__rc == VELO_CGKEYED_OK && velo__d->velo__values != NULL) {
        velo__d->velo__values[velo__at] = velo__v;
    } else if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
static inline int64_t
velo_cgdict_ii_get(velo_cgdict_ii *velo__d, int64_t velo__k,
                   velo_error_code_t *velo__err)
{
    /* A NULL container is the zero default of an earlier FAULTED read in the
     * same expression (`a[5][0]`: the outer read latched and returned 0);
     * the fault is already latched, first-wins -- never dereference it. */
    if (velo__d == NULL) {
        return 0;
    }
    int64_t velo__at = velo_cgdict_ii_find(velo__d, velo__k);
    if (velo__at < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
        return 0;
    }
    return velo__d->velo__values[velo__at];
}
/* del d[k] on a Dict[int|bool|enum, V]: velo_cgdict_del's int-key twin. */
static inline void
velo_cgdict_ii_del(velo_cgdict_ii *velo__d, int64_t velo__k,
                   velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return;
    }
    velo_list_i64 velo__kb = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_remove(
        &velo__kb, velo__k, velo_cgkeyed_int_ops(), &velo__col);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo_cgkeyed_dict_store(velo__d, &velo__kb, &velo__col);
    } else {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
    }
}
static inline velo_cgdict_ii *
velo_cgdict_ii_new(velo_arena_t *velo__arena, const int64_t *velo__keys,
                   const int64_t *velo__values, int64_t velo__n)
{
    velo_cgdict_ii *velo__d = velo_cgalloc(velo__arena, sizeof *velo__d);
    if (velo__d == NULL) {
        return &velo_cg_oom_dict_ii;
    }
    velo__d->velo__keys = (int64_t *)0;
    velo__d->velo__values = (int64_t *)0;
    velo__d->velo__len = 0;
    velo__d->velo__cap = 0;
    velo__d->velo__hashes = (int64_t *)0;
    velo__d->velo__index = (int64_t *)0;
    velo__d->velo__index_cap = 0;
    for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
        velo_cgdict_ii_set(velo__arena, velo__d, velo__keys[velo__i],
                           velo__values[velo__i]);
    }
    return velo__d;
}
/* The src->copy map of a crossing deep copy: keyed by
 * the SOURCE pointer (a struct, a container, a closure record), valued by its
 * copy in the destination arena. One map is threaded through a whole crossing
 * so a node reached by two paths copies ONCE, as the VM's cow_map shares it.
 * get: the copy of @p velo__src, NULL when not yet copied. put: record it and
 * return it. */
static inline void *
velo_cgseen_get(velo_cgdict_ii *velo__seen, const void *velo__src)
{
    int64_t velo__at =
        velo_cgdict_ii_find(velo__seen, (int64_t)(uintptr_t)velo__src);
    return velo__at >= 0 ? (void *)(uintptr_t)velo__seen->velo__values[velo__at]
                         : NULL;
}
static inline void *
velo_cgseen_put(velo_arena_t *velo__arena, velo_cgdict_ii *velo__seen,
                const void *velo__src, void *velo__copy)
{
    velo_cgdict_ii_set(velo__arena, velo__seen, (int64_t)(uintptr_t)velo__src,
                       (int64_t)(uintptr_t)velo__copy);
    return velo__copy;
}
/* Deep-copy a Dict[int, scalar] into @p arena. Keys and (scalar) values are
 * by-value int64 slots, so velo_cgdict_ii_new copies them faithfully; the
 * source's keys are unique so insertion just appends in order. NULL-safe. */
static inline velo_cgdict_ii *
velo_cgdict_ii_dup(velo_arena_t *velo__arena, const velo_cgdict_ii *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    return velo_cgdict_ii_new(velo__arena, velo__s->velo__keys,
                              velo__s->velo__values, velo__s->velo__len);
}

/* The SHALLOW copy of a STRUCT-keyed dict (`d.copy()`): every key
 * (a struct pointer, shared with the source) and value slot re-appended with
 * its CACHED hash through the shared grower, so the copy is a keyed body whose
 * index is current. velo_cgdict_ii_dup cannot serve: it re-inserts through
 * velo_cgdict_ii_set, which hashes the key by its int value (the pointer), and
 * a later struct-ops probe would then miss every key. The source's keys are
 * distinct, so nothing is probed; no user __hash__ runs. NULL-safe. */
static inline velo_cgdict_ii *
velo_cgdict_keyed_dup(velo_arena_t *velo__arena, const velo_cgdict_ii *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_cgdict_ii *velo__d = velo_cgdict_ii_new(
        velo__arena, (const int64_t *)0, (const int64_t *)0, 0);
    if (velo__d == &velo_cg_oom_dict_ii) {
        return velo__d;
    }
    for (int64_t velo__i = 0; velo__i < velo__s->velo__len; velo__i++) {
        velo_list_i64 velo__kb = velo_cgkeyed_dict_view(velo__d);
        velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                      sizeof(int64_t)};
        velo_cgkeyed_rc velo__rc = velo_cgkeyed_append_hashed(
            velo__arena, &velo__kb, velo__s->velo__keys[velo__i],
            velo__s->velo__hashes != NULL ? velo__s->velo__hashes[velo__i] : 0,
            &velo__col);
        velo_cgkeyed_dict_store(velo__d, &velo__kb, &velo__col);
        if (velo__rc != VELO_CGKEYED_OK) {
            velo_cgkeyed_raise_oom();
            return velo__d;
        }
        velo__d->velo__values[velo__d->velo__len - 1] =
            velo__s->velo__values[velo__i];
    }
    return velo__d;
}

/* THE HASHED POINTER MAP: source pointer -> copied pointer,
 * the identity map the `@export` converters thread through a struct graph so a
 * node reachable twice copies once and a cycle terminates. It replaced the
 * velo_cgdict_ii the S2 converters used for the same job, whose find is a
 * LINEAR SCAN — a crossing of n nodes cost O(n^2) (measured ~1.8 s at 100k
 * nodes each way), which is the one thing a `List[T]` of a hundred thousand
 * structs cannot afford. Open addressing with linear probing over a
 * power-of-two table kept at most half full; a key is never NULL (a None source
 * is answered before any lookup) so NULL marks an empty slot and no tombstone
 * exists — nothing is ever removed.
 *
 * OOM POSTURE, the same as every container here: the table grows through
 * velo_cgalloc, so a failed growth LATCHES and the insert is skipped — the
 * converter's prologue then sees the latched status and stops the walk (a node
 * not recorded is exactly how a back-edge would otherwise miss and a cycle
 * recurse without bound). The map is a by-VALUE struct a wrapper keeps on its
 * stack, zero-initialised (`{0}` is the empty map: no allocation until the
 * first insert), so there is no sentinel to guard against writing into. The
 * hash is a Fibonacci multiply of the address with the upper bits folded in,
 * which spreads the 16-byte-aligned arena pointers a struct copy produces.
 * Portable C11: `uintptr_t` arithmetic, no compiler intrinsic. */
typedef struct velo_cgptrmap {
    const void **velo__keys; /* NULL = an empty slot */
    void **velo__vals;
    int64_t velo__len;
    int64_t velo__cap; /* a power of two, or 0 before the first insert */
} velo_cgptrmap;

static inline int64_t
velo_cgptrmap_slot(const velo_cgptrmap *velo__m, const void *velo__k)
{
    uint64_t velo__h = (uint64_t)(uintptr_t)velo__k * 0x9E3779B97F4A7C15ull;
    velo__h ^= velo__h >> 32;
    return (int64_t)(velo__h & (uint64_t)(velo__m->velo__cap - 1));
}
/* The copy recorded for @p velo__k, or NULL when it was never recorded. */
static inline void *
velo_cgptrmap_find(const velo_cgptrmap *velo__m, const void *velo__k)
{
    if (velo__m->velo__cap == 0) {
        return NULL;
    }
    int64_t velo__i = velo_cgptrmap_slot(velo__m, velo__k);
    while (velo__m->velo__keys[velo__i] != NULL) {
        if (velo__m->velo__keys[velo__i] == velo__k) {
            return velo__m->velo__vals[velo__i];
        }
        velo__i = (velo__i + 1) & (velo__m->velo__cap - 1);
    }
    return NULL;
}
/* Record @p velo__v as the copy of @p velo__k (a key already present is
 * overwritten — the converters never do that; it keeps the function total).
 * Grows when the table would pass half full; a growth OOM latches and records
 * nothing (see the posture above). */
static inline void
velo_cgptrmap_set(velo_arena_t *velo__arena, velo_cgptrmap *velo__m,
                  const void *velo__k, void *velo__v)
{
    if ((velo__m->velo__len + 1) * 2 > velo__m->velo__cap) {
        int64_t velo__nc = velo__m->velo__cap > 0 ? velo__m->velo__cap * 2 : 16;
        const void **velo__nk = (const void **)velo_cgalloc(
            velo__arena, (size_t)velo__nc * sizeof *velo__nk);
        void **velo__nv = (void **)velo_cgalloc(
            velo__arena, (size_t)velo__nc * sizeof *velo__nv);
        if (velo__nk == NULL || velo__nv == NULL) {
            return;
        }
        memset((void *)velo__nk, 0, (size_t)velo__nc * sizeof *velo__nk);
        velo_cgptrmap velo__g = {velo__nk, velo__nv, 0, velo__nc};
        for (int64_t velo__i = 0; velo__i < velo__m->velo__cap; velo__i++) {
            if (velo__m->velo__keys[velo__i] != NULL) {
                int64_t velo__j =
                    velo_cgptrmap_slot(&velo__g, velo__m->velo__keys[velo__i]);
                while (velo__g.velo__keys[velo__j] != NULL) {
                    velo__j = (velo__j + 1) & (velo__nc - 1);
                }
                velo__g.velo__keys[velo__j] = velo__m->velo__keys[velo__i];
                velo__g.velo__vals[velo__j] = velo__m->velo__vals[velo__i];
                velo__g.velo__len++;
            }
        }
        *velo__m = velo__g;
    }
    int64_t velo__i = velo_cgptrmap_slot(velo__m, velo__k);
    while (velo__m->velo__keys[velo__i] != NULL &&
           velo__m->velo__keys[velo__i] != velo__k) {
        velo__i = (velo__i + 1) & (velo__m->velo__cap - 1);
    }
    if (velo__m->velo__keys[velo__i] == NULL) {
        velo__m->velo__keys[velo__i] = velo__k;
        velo__m->velo__len++;
    }
    velo__m->velo__vals[velo__i] = velo__v;
}
/* Append entry @p velo__i of the SOURCE str-keyed dict @p velo__s to @p
 * velo__d (a copy under construction) with @p velo__v as its value slot: a
 * FRESH copy of the key string (velo_cgstr_dup) carrying the source's CACHED
 * hash through the shared grower, so a dict crossing a task boundary re-hashes
 * no key (velo_cgset_str_dup is the Set twin, velo_cgdict_keyed_dup
 * the struct-keyed one). The source's keys are distinct, so nothing is probed.
 * The copy's hash is the source's because a str's hash is a function of its
 * bytes alone; a source with no hash column (never one these helpers built)
 * is hashed here -- a total-function guard, not a contract. Every dict copy of
 * a str-keyed source goes through it: velo_cgdict_si_dup, the array twin, and
 * the emitted struct- / closure-valued dict copies (codegen_struct.c). */
static inline void
velo_cgdict_copy_entry(velo_arena_t *velo__arena, velo_cgdict *velo__d,
                       const velo_cgdict *velo__s, int64_t velo__i,
                       int64_t velo__v)
{
    if (velo__d == &velo_cg_oom_dict) {
        return; /* the shared OOM value is never written */
    }
    velo_cgstr *velo__key =
        velo_cgstr_dup(velo__arena, (velo_cgstr *)velo__s->velo__keys[velo__i]);
    int64_t velo__h = 0;
    if (velo__s->velo__hashes != NULL) {
        velo__h = velo__s->velo__hashes[velo__i];
    } else {
        (void)velo_cgkeyed__str_hash_cb(
            (void *)0, (int64_t)(uintptr_t)velo__key, &velo__h);
    }
    velo_list_i64 velo__kb = velo_cgdict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_append_hashed(
        velo__arena, &velo__kb, (int64_t)(uintptr_t)velo__key, velo__h,
        &velo__col);
    velo_cgdict_store(velo__d, &velo__kb, &velo__col);
    if (velo__rc != VELO_CGKEYED_OK) {
        velo_cgkeyed_raise_oom();
        return;
    }
    velo__d->velo__values[velo__d->velo__len - 1] = velo__v;
}

/* Deep-copy a Dict[str, scalar] into @p arena: a fresh dict whose KEYS are
 * fresh string copies (velo_cgstr_dup) and whose values are by-value slots.
 * The boundary gate admits only a by-value scalar VALUE, so copying the value
 * slot is faithful (a by-reference value would alias the source arena).
 * NULL-safe. */
static inline velo_cgdict *
velo_cgdict_si_dup(velo_arena_t *velo__arena, const velo_cgdict *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_cgdict *velo__d =
        velo_cgdict_new(velo__arena, (velo_cgstr **)0, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        velo_cgdict_copy_entry(velo__arena, velo__d, velo__s, velo__k,
                               velo__s->velo__values[velo__k]);
    }
    return velo__d;
}

/* Dict structural equality: same length + every key of `a` present in `b` with
 * an EQUAL value (equal lengths make it a bijection, so no separate b-in-a
 * pass). The key compare is the dict's own find (velo_cgstr_eq for str keys,
 * int `==` for int keys). The value compare is by SLOT for int/bool/enum values
 * and by STRING VALUE (velo_cgstr_eq) for str values — a raw slot compare of a
 * str value would test pointer identity. Four combinations: {str,int}-keyed ×
 * {slot,str}-valued. A FLOAT-valued dict compares per-value DOUBLES
 * (velo_cgdict[_ii]_f64_eq — the slot compare would be bit-equality and
 * diverge from the VM on -0.0 / NaN).
 */
/* Slot-as-double equality (the float-container == leg): IEEE semantics,
 * matching the VM (-0.0 == +0.0; NaN != NaN). */
static inline bool
velo_cgslot_f64_eq(int64_t velo__a, int64_t velo__b)
{
    double velo__x;
    double velo__y;
    memcpy(&velo__x, &velo__a, sizeof velo__x);
    memcpy(&velo__y, &velo__b, sizeof velo__y);
    return velo__x == velo__y;
}
static inline bool
velo_cgdict_eq(velo_cgdict *velo__a, velo_cgdict *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at = velo_cgdict_find(
            velo__b, (velo_cgstr *)velo__a->velo__keys[velo__k]);
        if (velo__at < 0 ||
            velo__b->velo__values[velo__at] != velo__a->velo__values[velo__k]) {
            return false;
        }
    }
    return true;
}
static inline bool
velo_cgdict_str_eq(velo_cgdict *velo__a, velo_cgdict *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at = velo_cgdict_find(
            velo__b, (velo_cgstr *)velo__a->velo__keys[velo__k]);
        if (velo__at < 0 ||
            !velo_cgstr_opt_eq((velo_cgstr *)velo__a->velo__values[velo__k],
                               (velo_cgstr *)velo__b->velo__values[velo__at])) {
            return false;
        }
    }
    return true;
}
/* The float-VALUED dict variants: per-value DOUBLE compare (the slot
 * holds the bits; see velo_cgslot_f64_eq's IEEE note). */
static inline bool
velo_cgdict_f64_eq(velo_cgdict *velo__a, velo_cgdict *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at = velo_cgdict_find(
            velo__b, (velo_cgstr *)velo__a->velo__keys[velo__k]);
        if (velo__at < 0 ||
            !velo_cgslot_f64_eq(velo__a->velo__values[velo__k],
                                velo__b->velo__values[velo__at])) {
            return false;
        }
    }
    return true;
}
static inline bool
velo_cgdict_ii_eq(velo_cgdict_ii *velo__a, velo_cgdict_ii *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at =
            velo_cgdict_ii_find(velo__b, velo__a->velo__keys[velo__k]);
        if (velo__at < 0 ||
            velo__b->velo__values[velo__at] != velo__a->velo__values[velo__k]) {
            return false;
        }
    }
    return true;
}
static inline bool
velo_cgdict_ii_str_eq(velo_cgdict_ii *velo__a, velo_cgdict_ii *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at =
            velo_cgdict_ii_find(velo__b, velo__a->velo__keys[velo__k]);
        if (velo__at < 0 ||
            !velo_cgstr_opt_eq((velo_cgstr *)velo__a->velo__values[velo__k],
                               (velo_cgstr *)velo__b->velo__values[velo__at])) {
            return false;
        }
    }
    return true;
}
static inline bool
velo_cgdict_ii_f64_eq(velo_cgdict_ii *velo__a, velo_cgdict_ii *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at =
            velo_cgdict_ii_find(velo__b, velo__a->velo__keys[velo__k]);
        if (velo__at < 0 ||
            !velo_cgslot_f64_eq(velo__a->velo__values[velo__k],
                                velo__b->velo__values[velo__at])) {
            return false;
        }
    }
    return true;
}
/* Set / Dict equality over keyed bodies probed by @p velo__o (a composite
 * key, docs/composite-keys-design.md): same size, every element / key of a
 * present in b, and for a Dict an equal value by @p velo__vmode (0 the slot,
 * 1 a str by value, 2 a float as a double). */
static inline bool
velo_cgkeyed_set_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b,
                    const velo_cgkeyed_ops *velo__o,
                    velo_error_code_t *velo__err)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        if (!velo_cgkeyed_set_contains(velo__b, velo__a->velo__items[velo__k],
                                       velo__o, velo__err)) {
            return false;
        }
    }
    return true;
}
static inline bool
velo_cgkeyed_dict_eq(velo_cgdict_ii *velo__a, velo_cgdict_ii *velo__b,
                     const velo_cgkeyed_ops *velo__o, int velo__vmode,
                     velo_error_code_t *velo__err)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        int64_t velo__at = velo_cgkeyed_dict_find(
            velo__b, velo__a->velo__keys[velo__k], velo__o, velo__err);
        if (velo__at < 0) {
            return false;
        }
        int64_t velo__x = velo__a->velo__values[velo__k];
        int64_t velo__y = velo__b->velo__values[velo__at];
        bool velo__same =
            velo__vmode == 1
                ? velo_cgstr_opt_eq((velo_cgstr *)(uintptr_t)velo__x,
                                    (velo_cgstr *)(uintptr_t)velo__y)
            : velo__vmode == 2 ? velo_cgslot_f64_eq(velo__x, velo__y)
                               : velo__x == velo__y;
        if (!velo__same) {
            return false;
        }
    }
    return true;
}

/* Dict view methods (`d.keys()`/`d.values()`/`d.get(k, default)`). keys/values
 * build a fresh int64-slot list in insertion order — every key column (a str
 * key's pointer, an int key's value) and every value column is already int64
 * slots, so velo_cglist_i64_new copies them. get_or returns the value slot
 * at the key, or the default slot when absent (no fault, unlike _get). */
static inline velo_list_i64 *
velo_cgdict_si_keys(velo_arena_t *velo__arena, velo_cgdict *velo__d)
{
    return velo_cglist_i64_new(velo__arena, velo__d->velo__keys,
                               velo__d->velo__len);
}
static inline velo_list_i64 *
velo_cgdict_si_values(velo_arena_t *velo__arena, velo_cgdict *velo__d)
{
    return velo_cglist_i64_new(velo__arena, velo__d->velo__values,
                               velo__d->velo__len);
}
static inline velo_list_i64 *
velo_cgdict_ii_keys(velo_arena_t *velo__arena, velo_cgdict_ii *velo__d)
{
    return velo_cglist_i64_new(velo__arena, velo__d->velo__keys,
                               velo__d->velo__len);
}
static inline velo_list_i64 *
velo_cgdict_ii_values(velo_arena_t *velo__arena, velo_cgdict_ii *velo__d)
{
    return velo_cglist_i64_new(velo__arena, velo__d->velo__values,
                               velo__d->velo__len);
}
static inline int64_t
velo_cgdict_si_get_or(velo_cgdict *velo__d, velo_cgstr *velo__k,
                      int64_t velo__def)
{
    int64_t velo__at = velo_cgdict_find(velo__d, velo__k);
    return velo__at < 0 ? velo__def : velo__d->velo__values[velo__at];
}
static inline int64_t
velo_cgdict_ii_get_or(velo_cgdict_ii *velo__d, int64_t velo__k,
                      int64_t velo__def)
{
    int64_t velo__at = velo_cgdict_ii_find(velo__d, velo__k);
    return velo__at < 0 ? velo__def : velo__d->velo__values[velo__at];
}
/* d.setdefault(k, v): the value at k, after storing v there when k is
 * absent. */
static inline int64_t
velo_cgdict_si_setdefault(velo_cgdict *velo__d, velo_cgstr *velo__k,
                          int64_t velo__v, velo_arena_t *velo__arena)
{
    int64_t velo__at = velo_cgdict_find(velo__d, velo__k);
    if (velo__at >= 0) {
        return velo__d->velo__values[velo__at];
    }
    velo_cgdict_set(velo__arena, velo__d, velo__k, velo__v);
    return velo__v;
}
static inline int64_t
velo_cgdict_ii_setdefault(velo_cgdict_ii *velo__d, int64_t velo__k,
                          int64_t velo__v, velo_arena_t *velo__arena)
{
    int64_t velo__at = velo_cgdict_ii_find(velo__d, velo__k);
    if (velo__at >= 0) {
        return velo__d->velo__values[velo__at];
    }
    velo_cgdict_ii_set(velo__arena, velo__d, velo__k, velo__v);
    return velo__v;
}

#endif /* VELO_LANG_CGDICT_H */
