/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file list.c
 * @brief domain.velo list objects + per-run pool (see list.h).
 */

#include "velo/lang/list.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h> /* memset (a cell body's tail) */
#ifndef NDEBUG
#include <stdio.h> /* the Debug-only admissibility check's report */
#endif

#include "velo/arena.h"         /* the cells arena */
#include "velo/lang/cgkeyed.h"  /* the list core (velo_cglist_*) */
#include "velo/lang/cgstr.h"    /* velo_cgstr_span_eq (a str `in`) */
#include "velo/lang/int_ops.h"  /* velo_lang_islice_at (the cell walk) */
#include "velo/lang/slot.h"     /* the slot codec */
#include "velo/lang/string.h"   /* a str element (scalar_contains) */
#include "velo/memory_budget.h" /* the compile-time budget's wrappers */
#include "velo/memstats.h"
#include "velo/text_out.h"

/* Free @p list's body, its cells and the object (not its pool slot). */
static void
list_free(struct velo_lang_list *list)
{
    if (list->cells != NULL) {
        velo_arena_fini(list->cells);
        velo_memory_budget_free(list->cells);
    }
    velo_memory_budget_free(list->body.velo__items);
    velo_memory_budget_free(list);
}

/* Give every CELL-kinded slot in [@p from, @p to) of @p list its own None
 * cell (the cell invariant, list.h), making the cells arena on first use:
 * a NEW chunk's payload is sized to max(the cells this batch needs,
 * @p spare) x 16 B -- so a small AST list does not pay a
 * VELO_LANG_KEYED_ARENA_CHUNK chunk, and the append path (one cell per
 * call, @p spare = the body's remaining capacity) gets chunks that double
 * with the body instead of one chunk per element. A bare slot is left as
 * it is. false on OOM (the cells minted so far stay owned by the list). */
static bool
list_mint_cells(struct velo_lang_list *list, size_t from, size_t to,
                size_t spare)
{
    size_t need = 0;
    for (size_t i = from; i < to; i++) {
        if (velo_lang_slot_is_cell(velo_lang_list_slot_kind(list, i))) {
            need++;
        }
    }
    if (need == 0) {
        return true;
    }
    size_t chunk = (need > spare ? need : spare) * sizeof(velo_lang_cell_t);
    if (list->cells == NULL) {
        list->cells = velo_memory_budget_malloc(sizeof(*list->cells));
        if (list->cells == NULL) {
            return false;
        }
        velo_arena_init(list->cells, chunk);
        velo_arena_set_counted(list->cells); /* a Domain memory budget */
    } else {
        /* Only a chunk made from here on takes it (arena.c). */
        list->cells->chunk_size = chunk;
    }
    for (size_t i = from; i < to; i++) {
        velo_lang_type_kind_t kind = velo_lang_list_slot_kind(list, i);
        if (velo_lang_slot_is_cell(kind) &&
            !velo_lang_cell_store(list->cells, velo_lang_cell_none(),
                                  &list->body.velo__items[i])) {
            return false;
        }
    }
    return true;
}

/* velo_lang_list_new with both stamps: @p kinds (a heterogeneous tuple's
 * per-position kinds, or NULL) is set BEFORE the cells are minted. */
static struct velo_lang_list *
list_new_stamped(velo_lang_list_pool_t *pool, size_t count,
                 velo_lang_type_kind_t elem_kind,
                 const velo_lang_type_kind_t *kinds)
{
    struct velo_lang_list *list = velo_memory_budget_calloc(1, sizeof(*list));
    /* Zeroed slots: an unwritten slot loads as its kind's zero (0 / 0.0 /
     * False, or None for a pointer or cell kind -- DEC-412-S3c-1), and a
     * cell slot of 0 is "no cell yet" (the cell invariant, list.h). */
    int64_t *items =
        count > 0 ? velo_memory_budget_calloc(count, sizeof(*items)) : NULL;
    if (list == NULL || (count > 0 && items == NULL)) {
        velo_memory_budget_free(list);
        velo_memory_budget_free(items);
        return NULL;
    }
    list->body.velo__items = items;
    list->body.velo__len = (int64_t)count;
    list->body.velo__cap = (int64_t)count;
    list->elem_kind = elem_kind;
    list->kinds = kinds;
    if (!list_mint_cells(list, 0, count, 0)) {
        list_free(list);
        return NULL;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        /* items is a pointer-to-pointer array; cast both directions and size by
         * the element type (clang-tidy flags void*<->T** + sizeof(*p) on a
         * pointer-to-aggregate). */
        struct velo_lang_list **grown =
            (struct velo_lang_list **)velo_memory_budget_realloc(
                (void *)pool->items, newcap * sizeof(struct velo_lang_list *));
        if (grown == NULL) {
            list_free(list);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    list->owner = pool; /* ownership/lifetime domain (CoW across a boundary) */
    pool->items[pool->count++] = list;
    return list;
}

struct velo_lang_list *
velo_lang_list_new(velo_lang_list_pool_t *pool, size_t count,
                   velo_lang_type_kind_t elem_kind)
{
    return list_new_stamped(pool, count, elem_kind, NULL);
}

struct velo_lang_list *
velo_lang_tuple_new(velo_lang_list_pool_t *pool, size_t count,
                    const velo_lang_type_kind_t *kinds)
{
    /* No uniform element: elem_kind is ANY, and every position is read by
     * kinds[i] instead (velo_lang_list_slot_kind). */
    return list_new_stamped(pool, count, VELO_LT_ANY, kinds);
}

struct velo_lang_list *
velo_lang_list_new_like(velo_lang_list_pool_t *pool, size_t count,
                        const struct velo_lang_list *src)
{
    return list_new_stamped(pool, count, src->elem_kind, src->kinds);
}

#ifndef NDEBUG
static void velo_lang_list_check_store(const struct velo_lang_list *list,
                                       size_t i, velo_lang_cell_t c);
#endif

void
velo_lang_list_set(struct velo_lang_list *list, size_t i,
                   velo_lang_value_t value)
{
    /* A bare stamp: the codec never touches the cells arena, never fails
     * (velo_lang_slot_of aborts a Debug build on a cell stamp). */
    list->body.velo__items[i] =
        velo_lang_slot_of(velo_lang_list_slot_kind(list, i), value);
}

void
velo_lang_list_set_cell(struct velo_lang_list *list, size_t i,
                        velo_lang_cell_t c)
{
    velo_lang_type_kind_t kind = velo_lang_list_slot_kind(list, i);
    int64_t *slot = &list->body.velo__items[i];
    if (velo_lang_slot_is_cell(kind)) {
        /* Replace in place: the slot's cell is this list's own and nothing
         * aliases it (§12.3, the cell invariant in list.h). */
        *(velo_lang_cell_t *)(uintptr_t)*slot = c;
        return;
    }
#ifndef NDEBUG
    velo_lang_list_check_store(list, i, c);
#endif
    /* A bare stamp: the cell's payload, narrowed by the stamp. */
    *slot = velo_lang_cell_narrow_slot(c, kind);
}

/* Grow @p list by one slot (its cell minted when cell-stamped) and return
 * the new element's index, or SIZE_MAX on OOM; the caller stores into it. */
static size_t
list_grow_one(struct velo_lang_list *list)
{
    velo_list_i64 *body = &list->body;
    /* A list or uniform tuple only: a heterogeneous tuple never grows (its
     * kinds[] has its arity's length). */
    assert(list->kinds == NULL);
    bool cell = velo_lang_slot_is_cell(list->elem_kind);
    if (body->velo__len == body->velo__cap) {
        /* THE one growth rule both backends share (cgkeyed.h); the VM's
         * wrapper reallocs and frees the old body (DEC-412-S3-3 (c)). */
        int64_t newcap = velo_cglist_next_cap(body->velo__cap);
        int64_t *grown = velo_memory_budget_realloc(
            body->velo__items, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            return SIZE_MAX;
        }
        if (cell) {
            /* The new tail holds no cell yet (the cell invariant). */
            memset(grown + body->velo__cap, 0,
                   (size_t)(newcap - body->velo__cap) * sizeof(*grown));
        }
        body->velo__items = grown;
        body->velo__cap = newcap;
    }
    size_t at = (size_t)body->velo__len;
    /* A cell slot past the length is zero (mint one) or a dead cell a pop
     * left (reuse it). */
    if (cell && body->velo__items[at] == 0 &&
        !list_mint_cells(list, at, at + 1, (size_t)body->velo__cap - at)) {
        return SIZE_MAX;
    }
    return at;
}

bool
velo_lang_list_append(struct velo_lang_list *list, velo_lang_value_t value)
{
    size_t at = list_grow_one(list);
    if (at == SIZE_MAX) {
        return false;
    }
    velo_lang_list_set(list, at, value);
    list->body.velo__len++;
    return true;
}

bool
velo_lang_list_append_cell(struct velo_lang_list *list, velo_lang_cell_t c)
{
    size_t at = list_grow_one(list);
    if (at == SIZE_MAX) {
        return false;
    }
    velo_lang_list_set_cell(list, at, c);
    list->body.velo__len++;
    return true;
}

bool
velo_lang_list_insert(struct velo_lang_list *list, int64_t i,
                      velo_lang_value_t value)
{
    int64_t at = velo_cglist_insert_pos(list->body.velo__len, i);
    if (!velo_lang_list_append(list, value)) {
        return false;
    }
    velo_cglist_rotate_last_to(&list->body, at);
    return true;
}

bool
velo_lang_list_insert_cell(struct velo_lang_list *list, int64_t i,
                           velo_lang_cell_t c)
{
    int64_t at = velo_cglist_insert_pos(list->body.velo__len, i);
    if (!velo_lang_list_append_cell(list, c)) {
        return false;
    }
    velo_cglist_rotate_last_to(&list->body, at);
    return true;
}

bool
velo_lang_list_extend(struct velo_lang_list *list,
                      const struct velo_lang_list *src)
{
    int64_t n = src->body.velo__len;
    for (int64_t i = 0; i < n; i++) {
        /* Read before the append: when src is list, the append may move
         * the body. */
        velo_lang_cell_t c = velo_lang_list_get_cell(src, (size_t)i);
        if (!velo_lang_list_append_cell(list, c)) {
            return false;
        }
    }
    return true;
}

bool
velo_lang_list_pop(struct velo_lang_list *list, velo_lang_value_t *out)
{
    int64_t slot;
    if (!velo_cglist_pop_slot(&list->body, &slot)) {
        return false;
    }
    *out = velo_lang_slot_value(
        slot, velo_lang_list_slot_kind(list, (size_t)list->body.velo__len));
    return true;
}

bool
velo_lang_list_pop_cell(struct velo_lang_list *list, velo_lang_cell_t *out)
{
    int64_t slot;
    if (!velo_cglist_pop_slot(&list->body, &slot)) {
        return false;
    }
    *out = velo_lang_cell_of_slot(
        slot, velo_lang_list_slot_kind(list, (size_t)list->body.velo__len));
    return true;
}

bool
velo_lang_list_pop_at(struct velo_lang_list *list, int64_t i,
                      velo_lang_value_t *out)
{
    int64_t at;
    int64_t slot;
    if (!velo_cglist_pop_pos(list->body.velo__len, i, &at)) {
        return false;
    }
    velo_cglist_pop_at_slot(&list->body, at, &slot);
    *out = velo_lang_slot_value(
        slot, velo_lang_list_slot_kind(list, (size_t)list->body.velo__len));
    return true;
}

bool
velo_lang_list_pop_at_cell(struct velo_lang_list *list, int64_t i,
                           velo_lang_cell_t *out)
{
    int64_t at;
    int64_t slot;
    if (!velo_cglist_pop_pos(list->body.velo__len, i, &at)) {
        return false;
    }
    velo_cglist_pop_at_slot(&list->body, at, &slot);
    *out = velo_lang_cell_of_slot(
        slot, velo_lang_list_slot_kind(list, (size_t)list->body.velo__len));
    return true;
}

void
velo_lang_list_copy_into(struct velo_lang_list *dst,
                         const struct velo_lang_list *src, int64_t lo,
                         int64_t n, int64_t step)
{
    if (src->kinds == NULL && !velo_lang_slot_is_cell(src->elem_kind)) {
        /* Bare slots: a value or a pointer, copied as they are. */
        velo_cglist_walk(dst->body.velo__items, src->body.velo__items, lo, n,
                         step);
        return;
    }
    /* A cell body: each value into the cell @p dst already owns for that
     * slot (minted by its constructor), so no cell is ever shared. */
    for (int64_t j = 0; j < n; j++) {
        /* velo_lang_islice_at: the trailing `k += step` this
         * loop carried overflowed past the last element. */
        velo_lang_list_set_cell(
            dst, (size_t)j,
            velo_lang_list_get_cell(src,
                                    (size_t)velo_lang_islice_at(lo, step, j)));
    }
}

bool
velo_lang_list_scalar_eq(const struct velo_lang_list *a,
                         const struct velo_lang_list *b, bool *eq)
{
    if (a->kinds != NULL || b->kinds != NULL || a->elem_kind != b->elem_kind) {
        return false;
    }
    switch (a->elem_kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_BOOL:
        *eq = velo_cglist_slots_eq(&a->body, &b->body);
        return true;
    case VELO_LT_FLOAT:
        *eq = velo_cglist_f64_slots_eq(&a->body, &b->body);
        return true;
    default:
        return false;
    }
}

bool
velo_lang_list_scalar_contains(const struct velo_lang_list *list,
                               velo_lang_value_t key,
                               velo_lang_type_kind_t key_kind, bool *found)
{
    if (list->kinds != NULL) {
        return false;
    }
    /* The key's STATIC kind, never its tag. A bool key
     * arrives normalised to its 0/1 int (OP_IN), so it is int-like here. */
    bool key_int = key_kind == VELO_LT_INT || key_kind == VELO_LT_BOOL ||
                   key_kind == VELO_LT_ENUM || key_kind == VELO_LT_CHAR;
    switch (list->elem_kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    case VELO_LT_BOOL:
        if (!key_int) {
            return false; /* the checker never pairs one; the caller's floor */
        }
        *found = velo_cglist_contains_slot(&list->body, key.as.i);
        return true;
    case VELO_LT_FLOAT:
        if (!key_int && key_kind != VELO_LT_FLOAT) {
            return false;
        }
        *found = velo_cglist_f64_contains(
            &list->body, key_int ? (double)key.as.i : key.as.f);
        return true;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        if ((key_kind != VELO_LT_STRING && key_kind != VELO_LT_BYTES) ||
            key.as.str == NULL) {
            return false;
        }
        *found = false;
        for (size_t i = 0; i < velo_lang_list_len(list) && !*found; i++) {
            const struct velo_lang_string *e =
                velo_lang_list_get(list, i).as.str;
            *found = e != NULL &&
                     velo_cgstr_span_eq(velo_lang_str_bytes(e),
                                        (int64_t)velo_lang_str_len(e),
                                        velo_lang_str_bytes(key.as.str),
                                        (int64_t)velo_lang_str_len(key.as.str));
        }
        return true;
    default:
        return false;
    }
}

#ifndef NDEBUG
/**
 * @brief DEBUG ONLY: abort, naming the stamp and the tag, when cell @p c may
 *        not be stored as BARE element @p i of @p list (slot.h's
 *        velo_lang_slot_admits over velo_lang_list_slot_kind). Every cell
 *        store into a bare stamp (velo_lang_list_set_cell / _append_cell)
 *        runs it: a bare slot is read back by its STAMP, so a narrowing the
 *        stamp does not admit would be silently garbage (DEC-412-S3-5 (a);
 *        per position; a bare value has no tag,
 *        so only a cell's is checked).
 */
static void
velo_lang_list_check_store(const struct velo_lang_list *list, size_t i,
                           velo_lang_cell_t c)
{
    velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(c);
    velo_lang_type_kind_t stamp = velo_lang_list_slot_kind(list, i);
    if (!velo_lang_slot_admits(stamp, tag)) {
        velo_text_printf(
            stderr,
            "velo: internal error: a list element %zu stamped kind %d "
            "stored a value tagged %d (gitea #412 S3a/S3b, "
            "DEC-412-S3-5)\n",
            i, (int)stamp, (int)tag);
        abort();
    }
}
#endif

void
velo_lang_list_pool_rewind(velo_lang_list_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_LIST, pool->count, pool->cap);
    for (size_t i = mark; i < pool->count; i++) {
        list_free(pool->items[i]);
    }
    if (mark < pool->count) {
        pool->count = mark;
    }
}

void
velo_lang_list_pool_free(velo_lang_list_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_lang_list_pool_rewind(pool, 0);
    velo_memory_budget_free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}
