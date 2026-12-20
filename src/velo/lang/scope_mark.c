/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file scope_mark.c
 * @brief Scoped-pool marks and the per-frame slot table (see scope_mark.h).
 */

#include "velo/lang/scope_mark.h"

#include <stdint.h>

#include "velo/lang/array.h"
#include "velo/lang/dict.h"
#include "velo/lang/future_pool.h"
#include "velo/lang/list.h"
#include "velo/lang/range.h"
#include "velo/lang/set.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"

velo_lang_scope_mark_t
velo_lang_scope_mark_unset(void)
{
    velo_lang_scope_mark_t mark = {
        .string = SIZE_MAX,
        .list = SIZE_MAX,
        .structs = SIZE_MAX,
        .dict = SIZE_MAX,
        .set = SIZE_MAX,
        .range = SIZE_MAX,
        .array = SIZE_MAX,
        .futures = SIZE_MAX,
    };
    return mark;
}

/* A NULL pool's count reads as SIZE_MAX, so the rewind skips it either way. */
#define SCOPE_COUNT(pool) ((pool) != NULL ? (pool)->count : SIZE_MAX)

velo_lang_scope_mark_t
velo_lang_scope_mark(const velo_lang_scope_pools_t *pools)
{
    velo_lang_scope_mark_t mark = velo_lang_scope_mark_unset();
    if (pools == NULL) {
        return mark;
    }
    mark.string = SCOPE_COUNT(pools->string);
    mark.list = SCOPE_COUNT(pools->list);
    mark.structs = SCOPE_COUNT(pools->structs);
    mark.dict = SCOPE_COUNT(pools->dict);
    mark.set = SCOPE_COUNT(pools->set);
    mark.range = SCOPE_COUNT(pools->range);
    mark.array = SCOPE_COUNT(pools->array);
    mark.futures = SCOPE_COUNT(pools->futures);
    return mark;
}

#undef SCOPE_COUNT

void
velo_lang_scope_rewind(const velo_lang_scope_pools_t *pools,
                       const velo_lang_scope_mark_t *mark)
{
    if (pools == NULL || mark == NULL) {
        return;
    }
    /* Every rewind below is NULL-safe and a no-op at mark >= count. The
     * order is immaterial: no pool's objects reference another pool's for
     * their own free (a compound's items are malloc'd, not pooled). */
    velo_lang_string_pool_rewind(pools->string, mark->string);
    velo_lang_list_pool_rewind(pools->list, mark->list);
    velo_lang_struct_pool_rewind(pools->structs, mark->structs);
    velo_lang_dict_pool_rewind(pools->dict, mark->dict);
    velo_lang_set_pool_rewind(pools->set, mark->set);
    velo_lang_range_pool_rewind(pools->range, mark->range);
    velo_lang_array_pool_rewind(pools->array, mark->array);
    velo_lang_future_pool_rewind(pools->futures, mark->futures);
}

void
velo_lang_scope_slots_init(velo_lang_scope_slots_t *slots,
                           velo_lang_scope_mark_t *storage, size_t count)
{
    if (slots == NULL) {
        return;
    }
    slots->slots = storage;
    slots->count = (storage != NULL) ? count : 0;
    for (size_t i = 0; i < slots->count; i++) {
        slots->slots[i] = velo_lang_scope_mark_unset();
    }
}

bool
velo_lang_scope_slots_mark(velo_lang_scope_slots_t *slots, size_t depth,
                           const velo_lang_scope_pools_t *pools)
{
    if (slots == NULL || depth >= slots->count) {
        return false;
    }
    slots->slots[depth] = velo_lang_scope_mark(pools);
    return true;
}

bool
velo_lang_scope_slots_rewind(const velo_lang_scope_slots_t *slots, size_t depth,
                             const velo_lang_scope_pools_t *pools)
{
    if (slots == NULL || depth >= slots->count) {
        return false;
    }
    velo_lang_scope_rewind(pools, &slots->slots[depth]);
    return true;
}
