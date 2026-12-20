/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgserved.h
 * @brief The emitted C's served Dict calls: the codegen runtime's latch
 *        convention around velo/lang/served.h, the library the VM's SERVED_*
 *        opcodes call too.
 *
 * A key and a value travel as one int64 slot word, as in velo/lang/cgshared.h.
 * An op is a park: the task posts its request (@ref velo_cgserved_post) into
 * its own future slot, parks on it until the owner answers, then reads the
 * answer (@ref velo_cgserved_take), which releases the future and clears the
 * slot. A fault latches @c *velo__err with the shared fault wording.
 */
#ifndef VELO_LANG_CGSERVED_H
#define VELO_LANG_CGSERVED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"            /* velo_arena_t: a str answer's copy */
#include "velo/chan.h"             /* velo_chan_pool_t: the owning pool */
#include "velo/future.h"           /* velo_future_release */
#include "velo/lang/cgkeyed.h"     /* velo_cgdict_ii (the copy-in) */
#include "velo/lang/cgobj.h"       /* velo_cgdict, velo_cgstr_dup */
#include "velo/lang/cgrt.h"        /* velo_cgfault_kind */
#include "velo/lang/faultmsg.h"    /* the fault kinds */
#include "velo/lang/served.h"      /* the served Dict itself */
#include "velo/lang/shared_coll.h" /* the key / value modes */
#include "velo/types.h"            /* velo_error_code_t */

/** `served Dict[K, V]()` (or `{}`): a new served Dict whose owner task runs on
 *  the calling scheduler, held by @p velo__pool; NULL with OOM latched. */
static inline velo_lang_served_t *
velo_cgserved_new(velo_chan_pool_t *velo__pool,
                  velo_lang_shared_keys_t velo__keys,
                  velo_lang_shared_values_t velo__values,
                  velo_error_code_t *velo__err)
{
    velo_lang_served_t *velo__s =
        velo_lang_served_new(velo__pool, velo__keys, velo__values);
    if (velo__s == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
    return velo__s;
}

/** `served Dict[K, V](d)`: a new served Dict seeded with a Dict's @p velo__n
 *  entries (its key and value slot columns); NULL with OOM latched. */
static inline velo_lang_served_t *
velo_cgserved_of(velo_chan_pool_t *velo__pool,
                 velo_lang_shared_keys_t velo__keys,
                 velo_lang_shared_values_t velo__values,
                 const int64_t *velo__kcol, const int64_t *velo__vcol,
                 int64_t velo__n, velo_error_code_t *velo__err)
{
    velo_lang_served_t *velo__s =
        velo_lang_served_create(velo__keys, velo__values);
    for (int64_t velo__i = 0; velo__s != NULL && velo__i < velo__n; velo__i++) {
        if (!velo_lang_served_seed(velo__s, (uint64_t)velo__kcol[velo__i],
                                   (uint64_t)velo__vcol[velo__i])) {
            velo_lang_served_destroy(velo__s);
            velo__s = NULL;
        }
    }
    if (velo__s != NULL && !velo_lang_served_start(velo__s, velo__pool)) {
        velo__s = NULL; /* the start destroyed it */
    }
    if (velo__s == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
    return velo__s;
}

/** `served Dict[K, V](d)` from an int-keyed Dict. */
static inline velo_lang_served_t *
velo_cgserved_of_ii(velo_chan_pool_t *velo__pool, const velo_cgdict_ii *velo__d,
                    velo_lang_shared_values_t velo__values,
                    velo_error_code_t *velo__err)
{
    return velo_cgserved_of(
        velo__pool, VELO_LANG_SHARED_KEYS_WORD, velo__values,
        velo__d != NULL ? velo__d->velo__keys : NULL,
        velo__d != NULL ? velo__d->velo__values : NULL,
        velo__d != NULL ? velo__d->velo__len : 0, velo__err);
}

/** `served Dict[K, V](d)` from a str- or bytes-keyed Dict (its key slots are
 *  `velo_cgstr *` words). */
static inline velo_lang_served_t *
velo_cgserved_of_si(velo_chan_pool_t *velo__pool, const velo_cgdict *velo__d,
                    velo_lang_shared_values_t velo__values,
                    velo_error_code_t *velo__err)
{
    return velo_cgserved_of(velo__pool, VELO_LANG_SHARED_KEYS_STR, velo__values,
                            velo__d != NULL ? velo__d->velo__keys : NULL,
                            velo__d != NULL ? velo__d->velo__values : NULL,
                            velo__d != NULL ? velo__d->velo__len : 0,
                            velo__err);
}

/** Post one op (velo_lang_served_post) and return its future, the caller's
 *  one reference; NULL, nothing posted, when a fault is already latched (an
 *  operand's) or on OOM (latched). */
static inline velo_future_t *
velo_cgserved_post(velo_lang_served_t *velo__s, velo_lang_served_op_t velo__op,
                   velo_lang_shared_op_t velo__aug, bool velo__is_float,
                   int64_t velo__k, int64_t velo__v,
                   velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return NULL;
    }
    velo_future_t *velo__f =
        velo_lang_served_post(velo__s, velo__op, velo__aug, velo__is_float,
                              (uint64_t)velo__k, (uint64_t)velo__v);
    if (velo__f == NULL) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_OOM);
    }
    return velo__f;
}

/** The answer of the RESOLVED future in @p *velo__slot as a slot word (a str
 *  value copied into @p velo__arena when @p velo__values is STR); the future
 *  is released and @p *velo__slot cleared. A fault latches and answers 0. */
static inline int64_t
velo_cgserved_take(velo_future_t **velo__slot,
                   velo_lang_shared_values_t velo__values,
                   velo_arena_t *velo__arena, velo_error_code_t *velo__err)
{
    velo_future_t *velo__f = *velo__slot;
    *velo__slot = NULL;
    if (velo__f == NULL) {
        return 0;
    }
    uint64_t velo__w = 0;
    int velo__fault = velo_lang_served_take(velo__f, &velo__w);
    int64_t velo__r = (int64_t)velo__w;
    if (velo__fault == 0 && velo__values == VELO_LANG_SHARED_VALUES_STR) {
        velo__r = (int64_t)(uintptr_t)velo_cgstr_dup(
            velo__arena, (const velo_cgstr *)(uintptr_t)velo__w);
        if (velo__r == 0) {
            velo__fault = VELO_LANG_FAULT_OOM;
        }
    }
    velo_future_release(velo__f);
    if (velo__fault != 0) {
        velo_cgfault_kind(velo__err, (velo_lang_fault_kind_t)velo__fault);
        return 0;
    }
    return velo__r;
}

#endif /* VELO_LANG_CGSERVED_H */
