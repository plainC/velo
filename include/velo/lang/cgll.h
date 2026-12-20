/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgll.h
 * @brief The emitted C's LONG-LIVED stores (exit_plan.h's ll_stores;
 *        docs/memory-management-v3-design.md section 2): a store that keeps a
 *        value made in a rewinding pass copies it into, or builds it in, the
 *        task's long-lived arena `velo__ll` and grows its container there.
 *
 * cgobj.h includes this header at its end, so every program that has
 * cgobj.h's containers has these too.
 */

#ifndef VELO_LANG_CGLL_H
#define VELO_LANG_CGLL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/arena.h"        /* velo_arena_t */
#include "velo/lang/cgkeyed.h" /* velo_list_i64, the keyed probe */
#include "velo/lang/cgobj.h"   /* velo_cgstr, velo_cgdict, their stores */

/* A str slot's copy in @p velo__ll: the value a LONG-LIVED store keeps
 * (exit_plan.h's ll_stores; docs/memory-management-v3-design.md §2). */
static inline int64_t
velo_cgstr_keep_slot(velo_arena_t *velo__ll, int64_t velo__slot)
{
    return (int64_t)(uintptr_t)velo_cgstr_dup(
        velo__ll, (const velo_cgstr *)(uintptr_t)velo__slot);
}
/* `d[k] = v` kept long-lived: the Dict grows in @p velo__ll and a NEW key is
 * copied there (a present key keeps its own copy), so the pass that made
 * @p velo__k may rewind. One hash and one probe serve the lookup and the
 * insert: the copy is made between the probe and the append. */
static inline void
velo_cgdict_set_ll(velo_arena_t *velo__ll, velo_cgdict *velo__d,
                   velo_cgstr *velo__k, int64_t velo__v)
{
    if (velo__d == &velo_cg_oom_dict) {
        return; /* the shared OOM value is never written */
    }
    const velo_cgkeyed_ops *velo__o = velo_cgkeyed_str_ops();
    int64_t velo__q = (int64_t)(uintptr_t)velo__k;
    int64_t velo__h = 0;
    int64_t velo__at = -1;
    velo_list_i64 velo__kb = velo_cgdict_view(velo__d);
    velo_cgkeyed_col velo__col = {(void *)velo__d->velo__values,
                                  sizeof(int64_t)};
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_hash(velo__o, velo__q, &velo__h);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo__rc = velo_cgkeyed_find_h(&velo__kb, velo__q, velo__h, velo__o,
                                       &velo__at);
    }
    if (velo__rc == VELO_CGKEYED_OK && velo__at < 0) {
        velo_cgstr *velo__c = velo_cgstr_dup(velo__ll, velo__k);
        if (velo__c == &velo_cg_oom_str) {
            return; /* latched by the allocation; the Dict is unchanged */
        }
        velo__rc = velo_cgkeyed_append_hashed(velo__ll, &velo__kb,
                                              (int64_t)(uintptr_t)velo__c,
                                              velo__h, &velo__col);
        if (velo__rc == VELO_CGKEYED_OK) {
            velo__at = velo__kb.velo__len - 1;
        }
    }
    velo_cgdict_store(velo__d, &velo__kb, &velo__col);
    if (velo__rc == VELO_CGKEYED_OK && velo__d->velo__values != NULL) {
        velo__d->velo__values[velo__at] = velo__v;
    } else if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
/* `s.add(v)` kept long-lived: the Set grows in @p velo__ll and a NEW element
 * is copied there (velo_cgdict_set_ll's rule, with its one hash and one
 * probe). */
static inline void
velo_cgset_str_add_ll(velo_arena_t *velo__ll, velo_list_i64 *velo__s,
                      velo_cgstr *velo__v)
{
    if (velo__s == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written */
    }
    const velo_cgkeyed_ops *velo__o = velo_cgkeyed_str_ops();
    int64_t velo__q = (int64_t)(uintptr_t)velo__v;
    int64_t velo__h = 0;
    int64_t velo__at = -1;
    velo_cgkeyed_rc velo__rc = velo_cgkeyed_hash(velo__o, velo__q, &velo__h);
    if (velo__rc == VELO_CGKEYED_OK) {
        velo__rc =
            velo_cgkeyed_find_h(velo__s, velo__q, velo__h, velo__o, &velo__at);
    }
    if (velo__rc == VELO_CGKEYED_OK && velo__at < 0) {
        velo_cgstr *velo__c = velo_cgstr_dup(velo__ll, velo__v);
        if (velo__c == &velo_cg_oom_str) {
            return; /* latched by the allocation; the Set is unchanged */
        }
        velo__rc = velo_cgkeyed_append_hashed(velo__ll, velo__s,
                                              (int64_t)(uintptr_t)velo__c,
                                              velo__h, (velo_cgkeyed_col *)0);
    }
    if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
/* An append onto a stored place (`s = s + y`, `b.s = b.s + y`) in
 * @p velo__ll: on its open tail when @p velo__arena's tail chain reaches
 * @p velo__ll (velo_arena_tail_link), so every C hand-off and spawn through
 * @p velo__arena closes it; else an exact copy, the sound answer for a chain
 * that does not link it. */
static inline velo_cgstr *
velo_cgstr_append_ll(velo_arena_t *velo__arena, velo_arena_t *velo__ll,
                     velo_cgstr *velo__x, velo_cgstr *velo__y)
{
    for (const velo_arena_t *velo__k = velo__arena; velo__k != NULL;
         velo__k = velo__k->tail_peer) {
        if (velo__k == velo__ll) {
            return velo_cgstr_append(velo__ll, velo__x, velo__y);
        }
    }
    return velo_cgstr_concat(velo__ll, velo__x, velo__y);
}

#endif /* VELO_LANG_CGLL_H */
