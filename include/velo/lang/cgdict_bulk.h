/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgdict_bulk.h
 * @brief The Dict merge of the emitted C: `d | o` (NEW, a fresh dict) and
 *        `d |= o` / `d.update(o)` (UPDATE, @p d itself), over cgobj.h's
 *        native dicts with the algorithm the VM runs (cgkeyed_bulk.h).
 *
 * The source is a dict, or a List whose element slots a pair function splits
 * into a (key, value) slot pair, collected into a scratch dict first (a later
 * pair of an equal key wins). A value slot moves as it is: a task's slots all
 * live in its arena and a cell is immutable. An OOM raises; a struct key's
 * dunder fault is already latched in the caller's error slot.
 */

#ifndef VELO_LANG_CGDICT_BULK_H
#define VELO_LANG_CGDICT_BULK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"             /* velo_arena_t */
#include "velo/lang/cgkeyed.h"      /* velo_list_i64, velo_cgdict_ii */
#include "velo/lang/cgkeyed_bulk.h" /* the merge both backends run */
#include "velo/lang/cgobj.h"        /* velo_cgdict, the OOM singletons */
#include "velo/types.h"             /* velo_error_code_t */

/** Split the List element slot @p velo__elem into its key and value slots;
 *  @p velo__arena takes a value that must become a cell. */
typedef void (*velo_cgdict_pair_fn)(velo_arena_t *velo__arena,
                                    int64_t velo__elem, int64_t *velo__k,
                                    int64_t *velo__v);

/** A uniform tuple's pair (a List body): its first two slots. */
static inline void
velo_cgdict_pair_of_list(velo_arena_t *velo__arena, int64_t velo__elem,
                         int64_t *velo__k, int64_t *velo__v)
{
    const velo_list_i64 *velo__t = (const velo_list_i64 *)(uintptr_t)velo__elem;
    (void)velo__arena;
    *velo__k = velo__t->velo__items[0];
    *velo__v = velo__t->velo__items[1];
}

/* The merge on key-column views: the destination @p velo__dk / @p velo__dv,
 * NEW's first operand @p velo__ak / @p velo__av (NULL for UPDATE), and the
 * dict source @p velo__sk / @p velo__sv (NULL for a List source and for
 * `d |= d`). */
static inline void
velo_cgdict__bulk(velo_arena_t *velo__arena, velo_list_i64 *velo__dk,
                  velo_cgkeyed_col *velo__dv, const velo_list_i64 *velo__ak,
                  const int64_t *velo__av, const velo_list_i64 *velo__sk,
                  const int64_t *velo__sv, const velo_list_i64 *velo__pairs,
                  velo_cgdict_pair_fn velo__pair,
                  const velo_cgkeyed_ops *velo__o)
{
    velo_arena_t velo__scratch;
    velo_list_i64 velo__ck = {(int64_t *)0, 0, 0, (int64_t *)0,
                              (int64_t *)0, 0};
    velo_cgkeyed_col velo__cv = {(void *)0, sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc = VELO_CGKEYED_OK;
    velo_arena_init(&velo__scratch, 0);
    if (velo__ak != NULL) {
        velo__rc =
            velo_cgkeyed_bulk_copy(velo__arena, velo__dk, velo__dv, velo__ak,
                                   velo__av, (const velo_cgkeyed_bulk_xfer *)0);
    }
    if (velo__pairs != NULL) {
        for (int64_t velo__i = 0;
             velo__i < velo__pairs->velo__len && velo__rc == VELO_CGKEYED_OK;
             velo__i++) {
            int64_t velo__k = 0;
            int64_t velo__v = 0;
            velo__pair(velo__arena, velo__pairs->velo__items[velo__i], &velo__k,
                       &velo__v);
            velo__rc = velo_cgkeyed_bulk_collect_pair(&velo__scratch, &velo__ck,
                                                      &velo__cv, velo__k,
                                                      velo__v, velo__o);
        }
        velo__sk = &velo__ck;
        velo__sv = (const int64_t *)velo__cv.velo__base;
    }
    if (velo__rc == VELO_CGKEYED_OK && velo__sk != NULL) {
        velo__rc = velo_cgkeyed_bulk_merge(
            velo__arena, &velo__scratch, velo__dk, velo__dv, velo__sk, velo__sv,
            velo__o, (const velo_cgkeyed_bulk_xfer *)0);
    }
    velo_arena_fini(&velo__scratch);
    if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}

/** The Dict merge on a Dict[str, V]: @p velo__src or @p velo__pairs (with
 *  @p velo__pair) is the source, the other NULL. Returns the result dict. */
static inline velo_cgdict *
velo_cgdict_bulk(velo_arena_t *velo__arena, velo_cgkeyed_bulk_form velo__form,
                 velo_cgdict *velo__d, const velo_cgdict *velo__src,
                 const velo_list_i64 *velo__pairs,
                 velo_cgdict_pair_fn velo__pair,
                 const velo_error_code_t *velo__err)
{
    bool velo__new = velo__form == VELO_CGKEYED_BULK_NEW;
    if (*velo__err != VELO_SUCCESS) {
        return velo__new ? &velo_cg_oom_dict : velo__d;
    }
    velo_cgdict *velo__dst =
        velo__new ? velo_cgdict_new(velo__arena, (velo_cgstr **)0,
                                    (const int64_t *)0, 0)
                  : velo__d;
    if (velo__dst == &velo_cg_oom_dict) {
        return velo__dst; /* never written: see velo_cg_oom_list */
    }
    velo_list_i64 velo__dk = velo_cgdict_view(velo__dst);
    velo_list_i64 velo__ak = velo_cgdict_view(velo__d);
    velo_list_i64 velo__sk =
        velo__src != NULL ? velo_cgdict_view(velo__src) : velo__ak;
    velo_cgkeyed_col velo__dv = {(void *)velo__dst->velo__values,
                                 sizeof(int64_t)};
    velo_cgdict__bulk(
        velo__arena, &velo__dk, &velo__dv, velo__new ? &velo__ak : NULL,
        velo__d->velo__values,
        velo__src != NULL && velo__src != velo__dst ? &velo__sk : NULL,
        velo__src != NULL ? velo__src->velo__values : (const int64_t *)0,
        velo__pairs, velo__pair, velo_cgkeyed_str_ops());
    velo_cgdict_store(velo__dst, &velo__dk, &velo__dv);
    return velo__dst;
}

/** velo_cgdict_bulk on a Dict[<int-slot key>, V] with the int ops, or on a
 *  struct-keyed dict with its key's ops (the per-struct `bulk` helper). */
static inline velo_cgdict_ii *
velo_cgdict_ii_bulk(velo_arena_t *velo__arena,
                    velo_cgkeyed_bulk_form velo__form, velo_cgdict_ii *velo__d,
                    const velo_cgdict_ii *velo__src,
                    const velo_list_i64 *velo__pairs,
                    velo_cgdict_pair_fn velo__pair,
                    const velo_cgkeyed_ops *velo__o,
                    const velo_error_code_t *velo__err)
{
    bool velo__new = velo__form == VELO_CGKEYED_BULK_NEW;
    if (*velo__err != VELO_SUCCESS) {
        return velo__new ? &velo_cg_oom_dict_ii : velo__d;
    }
    velo_cgdict_ii *velo__dst =
        velo__new ? velo_cgdict_ii_new(velo__arena, (const int64_t *)0,
                                       (const int64_t *)0, 0)
                  : velo__d;
    if (velo__dst == &velo_cg_oom_dict_ii) {
        return velo__dst; /* never written: see velo_cg_oom_list */
    }
    velo_list_i64 velo__dk = velo_cgkeyed_dict_view(velo__dst);
    velo_list_i64 velo__ak = velo_cgkeyed_dict_view(velo__d);
    velo_list_i64 velo__sk =
        velo__src != NULL ? velo_cgkeyed_dict_view(velo__src) : velo__ak;
    velo_cgkeyed_col velo__dv = {(void *)velo__dst->velo__values,
                                 sizeof(int64_t)};
    velo_cgdict__bulk(
        velo__arena, &velo__dk, &velo__dv, velo__new ? &velo__ak : NULL,
        velo__d->velo__values,
        velo__src != NULL && velo__src != velo__dst ? &velo__sk : NULL,
        velo__src != NULL ? velo__src->velo__values : (const int64_t *)0,
        velo__pairs, velo__pair, velo__o);
    velo_cgkeyed_dict_store(velo__dst, &velo__dk, &velo__dv);
    return velo__dst;
}

#endif /* VELO_LANG_CGDICT_BULK_H */
