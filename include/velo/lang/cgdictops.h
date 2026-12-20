/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgdictops.h
 * @brief The emitted C's removing Set and Dict methods: `s.discard(x)`,
 *        `s.pop()`, `s.clear()`, `d.pop(k[, default])`, `d.popitem()` and
 *        `d.clear()`, over the keyed cores in cgkeyed.h (which the VM's
 *        executor calls too).
 *
 * cgobj.h includes this header at its end, so every program that has
 * cgobj.h's sets and dicts has these too. The helpers over a struct key are
 * emitted per struct (codegen_struct_keyed.c) on top of the velo_cgkeyed_*
 * wrappers here.
 */

#ifndef VELO_LANG_CGDICTOPS_H
#define VELO_LANG_CGDICTOPS_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/cgkeyed.h"  /* the keyed cores, velo_list_i64 */
#include "velo/lang/cgobj.h"    /* velo_cgstr, velo_cgdict, velo_cgdict_ii */
#include "velo/lang/cgrt.h"     /* velo_cgfault_kind */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_SET_POP_EMPTY, ... */
#include "velo/types.h"         /* velo_error_code_t */

/* s.discard(x): the element out when it is a member; a miss is no fault.
 * A struct element's __hash__ / __eq__ fault is already latched in
 * *@p velo__err by its callback. */
static inline void
velo_cgkeyed_set_discard(velo_list_i64 *velo__s, int64_t velo__q,
                         const velo_cgkeyed_ops *velo__o,
                         const velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return;
    }
    (void)velo_cgkeyed_remove(velo__s, velo__q, velo__o, (velo_cgkeyed_col *)0);
}

static inline void
velo_cgset_discard(velo_list_i64 *velo__s, int64_t velo__v,
                   const velo_error_code_t *velo__err)
{
    velo_cgkeyed_set_discard(velo__s, velo__v, velo_cgkeyed_int_ops(),
                             velo__err);
}

static inline void
velo_cgset_str_discard(velo_list_i64 *velo__s, velo_cgstr *velo__v,
                       const velo_error_code_t *velo__err)
{
    velo_cgkeyed_set_discard(velo__s, (int64_t)(uintptr_t)velo__v,
                             velo_cgkeyed_str_ops(), velo__err);
}

/* s.pop(): the LAST element in insertion order, out of the set; an empty set
 * faults. The slot comes back as stored, the caller reads it back per the
 * element type. Every set ctype shares it: no hash or eq callback runs. */
static inline int64_t
velo_cgset_pop(velo_list_i64 *velo__s, velo_error_code_t *velo__err)
{
    int64_t velo__key = 0;
    int64_t velo__unused = 0;
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return 0; /* a fault is already latched */
    }
    if (velo_cgkeyed_pop_last(velo__s, (velo_cgkeyed_col *)0, &velo__key,
                              &velo__unused) != VELO_CGKEYED_OK) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SET_POP_EMPTY);
        return 0;
    }
    return velo__key;
}

/* s.clear(): the shared OOM set is never written (velo_cgkeyed_clear skips an
 * empty body). */
static inline void
velo_cgset_clear(velo_list_i64 *velo__s)
{
    if (velo__s != NULL) {
        velo_cgkeyed_clear(velo__s);
    }
}

/* d.pop(k[, default]) over a keyed dict body: the value slot of the entry
 * taken out, or on a miss the default when @p velo__has_dflt, else "key not
 * found" (as d[k]). A struct key's callback fault is already latched. */
static inline int64_t
velo_cgkeyed_dict_pop(velo_cgdict_ii *velo__d, int64_t velo__q,
                      int64_t velo__dflt, int velo__has_dflt,
                      const velo_cgkeyed_ops *velo__o,
                      velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return 0;
    }
    velo_list_i64 velo__k = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    int64_t velo__v = 0;
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_pop_key(&velo__k, velo__q, velo__o, &velo__col, &velo__v);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo_cgkeyed_dict_store(velo__d, &velo__k, &velo__col);
        return velo__v;
    }
    if (velo__rc == VELO_CGKEYED_MISSING) {
        if (velo__has_dflt) {
            return velo__dflt;
        }
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
    }
    return 0;
}

static inline int64_t
velo_cgdict_ii_pop(velo_cgdict_ii *velo__d, int64_t velo__k, int64_t velo__dflt,
                   int velo__has_dflt, velo_error_code_t *velo__err)
{
    return velo_cgkeyed_dict_pop(velo__d, velo__k, velo__dflt, velo__has_dflt,
                                 velo_cgkeyed_int_ops(), velo__err);
}

static inline int64_t
velo_cgdict_pop(velo_cgdict *velo__d, velo_cgstr *velo__k, int64_t velo__dflt,
                int velo__has_dflt, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return 0;
    }
    velo_list_i64 velo__kb = velo_cgdict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    int64_t velo__v = 0;
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_pop_key(&velo__kb, (int64_t)(uintptr_t)velo__k,
                             velo_cgkeyed_str_ops(), &velo__col, &velo__v);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo_cgdict_store(velo__d, &velo__kb, &velo__col);
        return velo__v;
    }
    if (velo__rc == VELO_CGKEYED_MISSING) {
        if (velo__has_dflt) {
            return velo__dflt;
        }
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_KEY_NOT_FOUND);
    }
    return 0;
}

/* d.popitem(): the LAST entry in insertion order, out of the dict: its key
 * slot returned, its value slot in *@p velo__val; an empty dict faults. */
static inline int64_t
velo_cgdict_ii_popitem(velo_cgdict_ii *velo__d, int64_t *velo__val,
                       velo_error_code_t *velo__err)
{
    int64_t velo__key = 0;
    *velo__val = 0;
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return 0;
    }
    velo_list_i64 velo__k = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    if (velo_cgkeyed_pop_last(&velo__k, &velo__col, &velo__key, velo__val) !=
        VELO_CGKEYED_OK) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_DICT_POPITEM_EMPTY);
        return 0;
    }
    velo_cgkeyed_dict_store(velo__d, &velo__k, &velo__col);
    return velo__key;
}

static inline int64_t
velo_cgdict_popitem(velo_cgdict *velo__d, int64_t *velo__val,
                    velo_error_code_t *velo__err)
{
    int64_t velo__key = 0;
    *velo__val = 0;
    if (*velo__err != VELO_SUCCESS || velo__d == NULL) {
        return 0;
    }
    velo_list_i64 velo__k = velo_cgdict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    if (velo_cgkeyed_pop_last(&velo__k, &velo__col, &velo__key, velo__val) !=
        VELO_CGKEYED_OK) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_DICT_POPITEM_EMPTY);
        return 0;
    }
    velo_cgdict_store(velo__d, &velo__k, &velo__col);
    return velo__key;
}

/* d.clear(): every entry out; the shared OOM dicts (empty) are never
 * written. */
static inline void
velo_cgdict_ii_clear(velo_cgdict_ii *velo__d)
{
    if (velo__d == NULL || velo__d->velo__len == 0) {
        return;
    }
    velo_list_i64 velo__k = velo_cgkeyed_dict_view(velo__d);
    velo_cgkeyed_clear(&velo__k);
    velo__d->velo__len = velo__k.velo__len;
}

static inline void
velo_cgdict_clear(velo_cgdict *velo__d)
{
    if (velo__d == NULL || velo__d->velo__len == 0) {
        return;
    }
    velo_list_i64 velo__k = velo_cgdict_view(velo__d);
    velo_cgkeyed_clear(&velo__k);
    velo__d->velo__len = velo__k.velo__len;
}

#endif /* VELO_LANG_CGDICTOPS_H */
