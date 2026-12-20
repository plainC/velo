/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cglistops.h
 * @brief The emitted C's in-place List methods beyond append/insert/extend/
 *        pop(): pop(i), reverse, clear and sort, over the slot cores in
 *        cgkeyed.h (which the VM's natives call too).
 *
 * cgobj.h includes this header at its end, so every program that has
 * cgobj.h's lists has these too.
 */

#ifndef VELO_LANG_CGLISTOPS_H
#define VELO_LANG_CGLISTOPS_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/arena.h"         /* velo_arena_t */
#include "velo/lang/cgkeyed.h"  /* the slot cores, velo_cg_slot_to_f64 */
#include "velo/lang/cgobj.h"    /* velo_cgstr, velo_cgalloc, velo_cg_oom_list */
#include "velo/lang/cgrt.h"     /* velo_cgfault_kind */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_LIST_POP_RANGE */
#include "velo/lang/int_ops.h"  /* velo_lang_repeat_fits */
#include "velo/types.h"         /* velo_error_code_t */

/* xs.pop(i): the slot at the position, the later ones moving down. An empty
 * list faults as pop() does; a position that misses faults with its own text,
 * returning 0 (see velo_cglist_i64_pop for the zero read-back). */
static inline int64_t
velo_cglist_i64_pop_at(velo_list_i64 *velo__l, int64_t velo__i,
                       velo_error_code_t *velo__err)
{
    int64_t velo__at;
    int64_t velo__v;
    if (*velo__err != VELO_SUCCESS || velo__l == NULL) {
        return 0; /* a fault is already latched */
    }
    if (!velo_cglist_pop_pos(velo__l->velo__len, velo__i, &velo__at)) {
        velo_cgfault_kind(velo__err, velo__l->velo__len == 0
                                         ? VELO_LANG_FAULT_LIST_POP_EMPTY
                                         : VELO_LANG_FAULT_LIST_POP_RANGE);
        return 0;
    }
    velo_cglist_pop_at_slot(velo__l, velo__at, &velo__v);
    return velo__v;
}

/* xs.reverse() / xs.clear(): the shared OOM list is never written (see
 * velo_cg_oom_list). */
static inline void
velo_cglist_i64_reverse(velo_list_i64 *velo__l)
{
    if (velo__l != &velo_cg_oom_list) {
        velo_cglist_reverse(velo__l);
    }
}
static inline void
velo_cglist_i64_clear(velo_list_i64 *velo__l)
{
    if (velo__l != &velo_cg_oom_list) {
        velo_cglist_clear(velo__l);
    }
}

static inline bool
velo_cglist_less_int(int64_t velo__x, int64_t velo__y)
{
    return velo__x < velo__y;
}
static inline bool
velo_cglist_less_f64(int64_t velo__x, int64_t velo__y)
{
    return velo_cg_slot_to_f64(velo__x) < velo_cg_slot_to_f64(velo__y);
}
static inline bool
velo_cglist_less_str(int64_t velo__x, int64_t velo__y)
{
    return velo_cgstr_cmp((velo_cgstr *)velo__x, (velo_cgstr *)velo__y) < 0;
}

static inline bool
velo_cglist_eq_int(int64_t velo__x, int64_t velo__key)
{
    return velo__x == velo__key;
}
static inline bool
velo_cglist_eq_f64(int64_t velo__x, int64_t velo__key)
{
    return velo_cg_slot_to_f64(velo__x) == velo_cg_slot_to_f64(velo__key);
}
static inline bool
velo_cglist_eq_str(int64_t velo__x, int64_t velo__key)
{
    return velo_cgstr_eq((velo_cgstr *)velo__x, (velo_cgstr *)velo__key);
}

/* xs.index(x) / xs.count(x) / xs.remove(x) over the key's slot (the element
 * type's own store of x): a miss in index and remove faults, the answer 0
 * unread (see velo_cglist_i64_pop for the zero read-back). */
static inline int64_t
velo_cglist_i64_index(velo_list_i64 *velo__l, velo_cglist_eq_fn velo__eq,
                      int64_t velo__key, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__l == NULL) {
        return 0; /* a fault is already latched */
    }
    int64_t velo__at = velo_cglist_index_of(velo__l, velo__eq, velo__key);
    if (velo__at < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_LIST_INDEX_MISSING);
        return 0;
    }
    return velo__at;
}
static inline int64_t
velo_cglist_i64_count(velo_list_i64 *velo__l, velo_cglist_eq_fn velo__eq,
                      int64_t velo__key)
{
    return velo__l == NULL ? 0
                           : velo_cglist_count_of(velo__l, velo__eq, velo__key);
}
static inline void
velo_cglist_i64_remove(velo_list_i64 *velo__l, velo_cglist_eq_fn velo__eq,
                       int64_t velo__key, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__l == NULL ||
        velo__l == &velo_cg_oom_list) {
        return; /* a fault is already latched / the shared OOM value */
    }
    int64_t velo__at = velo_cglist_index_of(velo__l, velo__eq, velo__key);
    if (velo__at < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_LIST_REMOVE_MISSING);
        return;
    }
    int64_t velo__gone;
    velo_cglist_pop_at_slot(velo__l, velo__at, &velo__gone);
}

/* xs + ys: a new list of xs's slots then ys's (a raw slot copy, as extend:
 * a by-pointer element aliases, a minted cell is never written in place).
 * NULL is a latched fault's list: the result is then empty. */
static inline velo_list_i64 *
velo_cglist_i64_concat(velo_arena_t *velo__arena, velo_list_i64 *velo__a,
                       velo_list_i64 *velo__b)
{
    velo_list_i64 *velo__r =
        velo__a == NULL
            ? velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0)
            : velo_cglist_i64_new(velo__arena, velo__a->velo__items,
                                  velo__a->velo__len);
    if (velo__b != NULL) {
        velo_cglist_i64_extend(velo__arena, velo__r, velo__b);
    }
    return velo__r;
}

/* The product of a list's length and a repeat count, or false when it passes
 * VELO_LANG_REPEAT_MAX_LEN (an allocation failure's own edge, as
 * velo_cgstr_repeat takes it). */
static inline bool
velo_cglist_repeat_fits(int64_t velo__len, int64_t velo__n)
{
    return velo_lang_repeat_fits(velo__len, velo__n);
}

/* xs * n: a new list of xs repeated n times, empty for n <= 0. */
static inline velo_list_i64 *
velo_cglist_i64_repeat(velo_arena_t *velo__arena, velo_list_i64 *velo__a,
                       int64_t velo__n)
{
    if (velo__a == NULL || velo__n <= 0 || velo__a->velo__len == 0) {
        return velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    }
    if (!velo_cglist_repeat_fits(velo__a->velo__len, velo__n)) {
        if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY,
                                   VELO_LANG_FAULT_OOM)) {
            velo_cgalloc_die();
        }
        return &velo_cg_oom_list;
    }
    velo_list_i64 *velo__r = velo_cglist_i64_new(
        velo__arena, velo__a->velo__items, velo__a->velo__len);
    for (int64_t velo__k = 1; velo__k < velo__n; velo__k++) {
        int64_t velo__before = velo__r->velo__len;
        velo_cglist_i64_extend(velo__arena, velo__r, velo__a);
        if (velo__r->velo__len != velo__before + velo__a->velo__len) {
            break; /* an append latched OOM: stop, not spin to n */
        }
    }
    return velo__r;
}

/* xs *= n: xs grows to n copies of itself, n <= 0 empties it. */
static inline void
velo_cglist_i64_repeat_in(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                          int64_t velo__n)
{
    if (velo__l == NULL || velo__l == &velo_cg_oom_list) {
        return;
    }
    int64_t velo__len = velo__l->velo__len;
    if (velo__n <= 0) {
        velo_cglist_clear(velo__l);
        return;
    }
    if (velo__len == 0) {
        return; /* nothing to repeat: not a loop to n */
    }
    if (!velo_cglist_repeat_fits(velo__len, velo__n)) {
        if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY,
                                   VELO_LANG_FAULT_OOM)) {
            velo_cgalloc_die();
        }
        return;
    }
    for (int64_t velo__k = 1; velo__k < velo__n; velo__k++) {
        for (int64_t velo__i = 0; velo__i < velo__len; velo__i++) {
            int64_t velo__before = velo__l->velo__len;
            velo_cglist_i64_append(velo__arena, velo__l,
                                   velo__l->velo__items[velo__i]);
            if (velo__l->velo__len == velo__before) {
                return;
            }
        }
    }
}

/* xs.sort(reverse): the stable merge sort of cgkeyed.h by @p velo__less over
 * a scratch copy taken from the arena and handed back before returning, so a
 * sort in a loop stays flat. A scratch that cannot be had takes the allocation
 * failure's own edge. */
static inline void
velo_cglist_i64_sort(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                     velo_cglist_less_fn velo__less, int64_t velo__rev)
{
    if (velo__l == &velo_cg_oom_list || velo__l->velo__len < 2) {
        return;
    }
    velo_arena_mark_t velo__mark = velo_arena_mark(velo__arena);
    int64_t *velo__tmp =
        velo_cgalloc(velo__arena, (size_t)velo__l->velo__len * sizeof(int64_t));
    if (velo__tmp == NULL) {
        if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY,
                                   VELO_LANG_FAULT_OOM)) {
            velo_cgalloc_die();
        }
        return;
    }
    velo_cglist_sort_slots(velo__l, velo__less, velo__rev != 0, velo__tmp);
    velo_arena_rewind(velo__arena, velo__mark); /* nothing else allocated */
}

#endif /* VELO_LANG_CGLISTOPS_H */
