/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_pool_rewind.c
 * @brief Unit tests for the scoped-pool rewind primitives (gitea #228 S0): the
 *        seven VM value-pool rewinds, the bundled scope mark, and the
 *        per-frame depth-indexed slot table (velo/lang/scope_mark.h). The
 *        future pool's settled-only rewind has its own cases in
 *        test_lang_future_pool.c.
 *
 * Every rewind must (1) leave everything below the mark in place and
 * byte-identical, (2) set count to the mark and keep cap, (3) be a no-op on a
 * second rewind to the same mark and at mark >= count. Whether the objects it
 * dropped were actually FREED is visible only to LeakSanitizer: this binary
 * runs instrumented in asan_runtime_tier, where a rewind that merely reset
 * count would leak every object it dropped (pool_free no longer sees them).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/config.h" /* VELO_CONFIG_APPEND_TAILS */
#include "velo/future.h"
#include "velo/lang/array.h"
#include "velo/lang/dict.h"
#include "velo/lang/dtype.h"
#include "velo/lang/future_pool.h"
#include "velo/lang/list.h"
#include "velo/lang/range.h"
#include "velo/lang/scope_mark.h"
#include "velo/lang/set.h"
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/value.h"

#include "unity.h"

static velo_lang_string_pool_t g_strings;
static velo_lang_list_pool_t g_lists;
static velo_lang_struct_pool_t g_structs;
/* The decl-less all-cell layout the hand-minted structs are stamped with
 * (gitea #560 S2). */
static velo_lang_struct_layouts_t g_layouts;
static velo_lang_dict_pool_t g_dicts;
static velo_lang_set_pool_t g_sets;
static velo_lang_range_pool_t g_ranges;
static velo_lang_array_pool_t g_arrays;
static velo_lang_future_pool_t g_futures;
static velo_lang_scope_pools_t g_pools;

void
setUp(void)
{
    memset(&g_strings, 0, sizeof g_strings);
    memset(&g_lists, 0, sizeof g_lists);
    memset(&g_structs, 0, sizeof g_structs);
    memset(&g_layouts, 0, sizeof g_layouts);
    memset(&g_dicts, 0, sizeof g_dicts);
    memset(&g_sets, 0, sizeof g_sets);
    memset(&g_ranges, 0, sizeof g_ranges);
    memset(&g_arrays, 0, sizeof g_arrays);
    memset(&g_futures, 0, sizeof g_futures);
    g_pools = (velo_lang_scope_pools_t){
        .string = &g_strings,
        .list = &g_lists,
        .structs = &g_structs,
        .dict = &g_dicts,
        .set = &g_sets,
        .range = &g_ranges,
        .array = &g_arrays,
        .futures = &g_futures,
    };
}

void
tearDown(void)
{
    velo_lang_string_pool_free(&g_strings);
    velo_lang_list_pool_free(&g_lists);
    velo_lang_struct_pool_free(&g_structs);
    velo_lang_struct_layouts_free(&g_layouts);
    velo_lang_dict_pool_free(&g_dicts);
    velo_lang_set_pool_free(&g_sets);
    velo_lang_range_pool_free(&g_ranges);
    velo_lang_array_pool_free(&g_arrays);
    velo_lang_future_pool_free(&g_futures);
}

/* ---- mint one of each, with its malloc'd interior populated -------------- */

static void
mint_string(int i)
{
    char text[32];
    int n = snprintf(text, sizeof text, "string-%d", i);
    TEST_ASSERT_NOT_NULL(velo_lang_string_new(&g_strings, text, (size_t)n));
}

static void
mint_list(int i)
{
    struct velo_lang_list *l = velo_lang_list_new(&g_lists, 0, VELO_LT_INT);
    TEST_ASSERT_NOT_NULL(l);
    for (int k = 0; k < 5; k++) { /* grows the items array past its first */
        TEST_ASSERT_TRUE(velo_lang_list_append(l, velo_lang_int(i * 10 + k)));
    }
}

/* The struct pool is an ARENA since gitea #560 S4: its mark is a byte
 * POSITION, not an object count, and it keeps no per-object array. So the
 * test records, per logical index i, the object minted and the pool's
 * position right after it: the mark that keeps i + 1 survivors. */
#define STRUCT_MINTS_MAX 16
static struct velo_lang_struct *g_struct_objs[STRUCT_MINTS_MAX];
static size_t g_struct_pos[STRUCT_MINTS_MAX];

/* The struct pool's mark that keeps @p n survivors (0 keeps none). */
static size_t
struct_mark(size_t n)
{
    return n == 0 ? 0 : g_struct_pos[n - 1];
}

static void
mint_struct(int i)
{
    struct velo_lang_struct *s = velo_lang_struct_new(
        &g_structs, velo_lang_struct_layouts_cells(&g_layouts, 3));
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_TRUE(i >= 0 && i < STRUCT_MINTS_MAX);
    velo_lang_struct_set_cell(
        s, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(i)));
    g_struct_objs[i] = s;
    g_struct_pos[i] = g_structs.count;
}

static void
mint_dict(int i)
{
    /* bare int values (gitea #72 S5) */
    struct velo_lang_dict *d =
        velo_lang_dict_new(&g_dicts, VELO_LT_INT, VELO_LT_INT);
    TEST_ASSERT_NOT_NULL(d);
    for (int k = 0; k < 4; k++) { /* entries + hash index both allocate */
        TEST_ASSERT_TRUE(
            velo_lang_dict_set(d, velo_lang_int(k), velo_lang_int(i), NULL));
    }
}

static void
mint_set(int i)
{
    struct velo_lang_set *s = velo_lang_set_new(&g_sets);
    TEST_ASSERT_NOT_NULL(s);
    for (int k = 0; k < 4; k++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(s, velo_lang_int(i * 10 + k), NULL));
    }
}

static void
mint_range(int i)
{
    TEST_ASSERT_NOT_NULL(velo_lang_range_new(&g_ranges, 0, i + 1, 1));
}

static struct velo_lang_array *
mint_array(int i)
{
    int64_t shape[1] = {4};
    struct velo_lang_array *a =
        velo_lang_array_new(&g_arrays, VELO_DTYPE_F64, shape, 1);
    TEST_ASSERT_NOT_NULL(a);
    ((double *)a->data)[0] = (double)i;
    return a;
}

static void
mint_one_of_each(int i)
{
    mint_string(i);
    mint_list(i);
    mint_struct(i);
    mint_dict(i);
    mint_set(i);
    mint_range(i);
    (void)mint_array(i);
}

/* The survivors below a mark are the SAME objects with the SAME contents. */
static void
assert_survivors(size_t n)
{
    TEST_ASSERT_EQUAL_size_t(n, g_strings.count);
    TEST_ASSERT_EQUAL_size_t(n, g_lists.count);
    TEST_ASSERT_EQUAL_size_t(struct_mark(n), g_structs.count);
    TEST_ASSERT_EQUAL_size_t(n, g_dicts.count);
    TEST_ASSERT_EQUAL_size_t(n, g_sets.count);
    TEST_ASSERT_EQUAL_size_t(n, g_ranges.count);
    TEST_ASSERT_EQUAL_size_t(n, g_arrays.count);
    for (size_t i = 0; i < n; i++) {
        char text[32];
        int len = snprintf(text, sizeof text, "string-%d", (int)i);
        TEST_ASSERT_EQUAL_size_t((size_t)len,
                                 velo_lang_str_len(g_strings.items[i]));
        TEST_ASSERT_EQUAL_MEMORY(text, velo_lang_str_bytes(g_strings.items[i]),
                                 (size_t)len);
        TEST_ASSERT_EQUAL_size_t(5, velo_lang_list_len(g_lists.items[i]));
        TEST_ASSERT_EQUAL_INT64((int64_t)i * 10 + 4,
                                velo_lang_list_get(g_lists.items[i], 4).as.i);
        TEST_ASSERT_EQUAL_INT64(
            (int64_t)i, velo_lang_struct_get_cell(g_struct_objs[i], 0).as.i);
        TEST_ASSERT_EQUAL_size_t(4, velo_lang_dict_count(g_dicts.items[i]));
        TEST_ASSERT_EQUAL_size_t(4, velo_lang_set_count(g_sets.items[i]));
        TEST_ASSERT_EQUAL_INT64((int64_t)i + 1, g_ranges.items[i]->stop);
        /* Exact small integers (Unity's double support is compiled out). */
        TEST_ASSERT_TRUE((double)i == ((double *)g_arrays.items[i]->data)[0]);
    }
}

/* ---- the seven value-pool rewinds, one at a time ------------------------- */

/* gitea #1798: velo_lang_string_pool_place moves a string past a mark to
 * the mark, so a rewind to one past it keeps that string, uncopied, and
 * frees the rest; a string below the mark, or NULL, is not moved. (A string
 * sharing an append's buffer is refused too; test_lang_codegen_emit_stdlib's
 * datasets_pipeline_end_to_end reads one carried across a rewind.) */
void
test_string_pool_place_keeps_one_past_the_mark(void)
{
    struct velo_lang_string *s[6];
    for (int i = 0; i < 6; i++) {
        char text[8];
        int n = snprintf(text, sizeof text, "s%d", i);
        s[i] = velo_lang_string_new(&g_strings, text, (size_t)n);
        TEST_ASSERT_NOT_NULL(s[i]);
    }
    TEST_ASSERT_FALSE(velo_lang_string_pool_place(&g_strings, 2, s[1]));
    TEST_ASSERT_FALSE(velo_lang_string_pool_place(&g_strings, 2, NULL));
    TEST_ASSERT_FALSE(velo_lang_string_pool_place(NULL, 2, s[4]));
    TEST_ASSERT_TRUE(velo_lang_string_pool_place(&g_strings, 2, s[4]));
    TEST_ASSERT_EQUAL_PTR(s[4], g_strings.items[2]);
    TEST_ASSERT_EQUAL_PTR(s[2], g_strings.items[4]);
    velo_lang_string_pool_rewind(&g_strings, 3);
    TEST_ASSERT_EQUAL_size_t(3, g_strings.count);
    TEST_ASSERT_EQUAL_STRING_LEN("s4", velo_lang_str_bytes(s[4]), 2);
    TEST_ASSERT_EQUAL_PTR(s[0], g_strings.items[0]);
    TEST_ASSERT_EQUAL_PTR(s[1], g_strings.items[1]);
}

void
test_value_pool_rewinds_free_past_mark_keep_below(void)
{
    for (int i = 0; i < 3; i++) {
        mint_one_of_each(i);
    }
    const size_t mark = 3;
    for (int i = 3; i < 9; i++) {
        mint_one_of_each(i);
    }
    size_t caps[7] = {g_strings.cap, g_lists.cap,  g_structs.cap, g_dicts.cap,
                      g_sets.cap,    g_ranges.cap, g_arrays.cap};

    velo_lang_string_pool_rewind(&g_strings, mark);
    velo_lang_list_pool_rewind(&g_lists, mark);
    velo_lang_struct_pool_rewind(&g_structs, struct_mark(mark));
    velo_lang_dict_pool_rewind(&g_dicts, mark);
    velo_lang_set_pool_rewind(&g_sets, mark);
    velo_lang_range_pool_rewind(&g_ranges, mark);
    velo_lang_array_pool_rewind(&g_arrays, mark);

    assert_survivors(mark);
    size_t after[7] = {g_strings.cap, g_lists.cap,  g_structs.cap, g_dicts.cap,
                       g_sets.cap,    g_ranges.cap, g_arrays.cap};
    TEST_ASSERT_EQUAL_MEMORY(caps, after, sizeof caps); /* cap is KEPT */

    /* A second rewind to the same mark, and a stale one past count, are
     * no-ops. */
    velo_lang_string_pool_rewind(&g_strings, mark);
    velo_lang_list_pool_rewind(&g_lists, mark + 4);
    velo_lang_struct_pool_rewind(&g_structs, struct_mark(mark));
    velo_lang_dict_pool_rewind(&g_dicts, mark + 4);
    velo_lang_set_pool_rewind(&g_sets, mark);
    velo_lang_range_pool_rewind(&g_ranges, mark + 4);
    velo_lang_array_pool_rewind(&g_arrays, mark);
    assert_survivors(mark);

    /* The pools mint again into the slots the rewind vacated. */
    mint_one_of_each(3);
    assert_survivors(mark + 1);
}

void
test_value_pool_rewind_to_zero_empties_and_keeps_the_array(void)
{
    mint_one_of_each(0);
    mint_one_of_each(1);
    velo_lang_string_pool_rewind(&g_strings, 0);
    velo_lang_list_pool_rewind(&g_lists, 0);
    velo_lang_struct_pool_rewind(&g_structs, 0);
    velo_lang_dict_pool_rewind(&g_dicts, 0);
    velo_lang_set_pool_rewind(&g_sets, 0);
    velo_lang_range_pool_rewind(&g_ranges, 0);
    velo_lang_array_pool_rewind(&g_arrays, 0);
    assert_survivors(0);
    TEST_ASSERT_NOT_NULL(g_strings.items);
    TEST_ASSERT_NOT_NULL(g_arrays.items);
}

void
test_value_pool_rewinds_are_null_safe(void)
{
    velo_lang_string_pool_rewind(NULL, 0);
    velo_lang_list_pool_rewind(NULL, 0);
    velo_lang_struct_pool_rewind(NULL, 0);
    velo_lang_dict_pool_rewind(NULL, 0);
    velo_lang_set_pool_rewind(NULL, 0);
    velo_lang_range_pool_rewind(NULL, 0);
    velo_lang_array_pool_rewind(NULL, 0);
    /* ...and an empty pool at mark 0 is the empty-scope no-op. */
    velo_lang_string_pool_rewind(&g_strings, 0);
    TEST_ASSERT_EQUAL_size_t(0, g_strings.count);
}

/* The struct pool is an ARENA (gitea #560 S4): a rewind keeps the chunks, so
 * re-minting past a mark reuses the SAME bytes -- zeroed again, every field
 * None -- and reserves nothing new, across many chunk boundaries. */
void
test_struct_pool_rewind_reuses_the_arena(void)
{
    const velo_lang_struct_layout_t *L =
        velo_lang_struct_layouts_cells(&g_layouts, 3);
    TEST_ASSERT_NOT_NULL(L);
    struct velo_lang_struct *keep = velo_lang_struct_new(&g_structs, L);
    TEST_ASSERT_NOT_NULL(keep);
    velo_lang_struct_set_cell(
        keep, 2, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(42)));
    const size_t mark = g_structs.count;
    struct velo_lang_struct *first[1000];
    for (int k = 0; k < 1000; k++) {
        first[k] = velo_lang_struct_new(&g_structs, L);
        TEST_ASSERT_NOT_NULL(first[k]);
        velo_lang_struct_set_cell(
            first[k], 1,
            velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(k + 1)));
    }
    const size_t cap = g_structs.cap;
    TEST_ASSERT_TRUE(cap >= 1000 * (sizeof(struct velo_lang_struct) + L->size));
    velo_lang_struct_pool_rewind(&g_structs, mark);
    TEST_ASSERT_EQUAL_size_t(mark, g_structs.count);
    for (int k = 0; k < 1000; k++) {
        struct velo_lang_struct *s = velo_lang_struct_new(&g_structs, L);
        TEST_ASSERT_EQUAL_PTR(first[k], s); /* the same bytes, in order */
        TEST_ASSERT_EQUAL_INT(
            VELO_LANG_NONE,
            VELO_LANG_CELL_TAG_READ(velo_lang_struct_get_cell(s, 1)));
    }
    TEST_ASSERT_EQUAL_size_t(cap, g_structs.cap); /* nothing reserved */
    TEST_ASSERT_EQUAL_INT64(42, velo_lang_struct_get_cell(keep, 2).as.i);
}

/* MM v4 slice C2: a per-call pool's structs join the pool at its position
 * (velo_lang_struct_pool_adopt), so a rewind to a mark taken before reclaims
 * them, and the kept chunks trade places, so a pool adopted once per pass
 * reserves nothing new after the second pass. */
void
test_struct_pool_adopt_joins_and_trades_spares(void)
{
    const velo_lang_struct_layout_t *L =
        velo_lang_struct_layouts_cells(&g_layouts, 2);
    TEST_ASSERT_NOT_NULL(L);
    struct velo_lang_struct *keep = velo_lang_struct_new(&g_structs, L);
    TEST_ASSERT_NOT_NULL(keep);
    velo_lang_struct_set_cell(
        keep, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(7)));
    const size_t mark = g_structs.count;
    velo_lang_struct_pool_t from = {0};
    size_t steady = 0;
    for (int pass = 0; pass < 20; pass++) {
        struct velo_lang_struct *made[300];
        for (int k = 0; k < 300; k++) {
            made[k] = velo_lang_struct_new(&from, L);
            TEST_ASSERT_NOT_NULL(made[k]);
            velo_lang_struct_set_cell(
                made[k], 1,
                velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(pass + k)));
        }
        velo_lang_struct_pool_adopt(&g_structs, &from);
        TEST_ASSERT_EQUAL_size_t(0, from.count);
        TEST_ASSERT_TRUE(g_structs.count > mark);
        for (int k = 0; k < 300; k++) {
            TEST_ASSERT_EQUAL_INT64(pass + k,
                                    velo_lang_struct_get_cell(made[k], 1).as.i);
        }
        velo_lang_struct_pool_rewind(&g_structs, mark);
        TEST_ASSERT_EQUAL_size_t(mark, g_structs.count);
        if (pass == 2) {
            steady = g_structs.cap + from.cap;
        } else if (pass > 2) {
            TEST_ASSERT_EQUAL_size_t(steady, g_structs.cap + from.cap);
        }
    }
    velo_lang_struct_pool_adopt(&g_structs, &from); /* minted nothing */
    TEST_ASSERT_EQUAL_size_t(mark, g_structs.count);
    TEST_ASSERT_EQUAL_INT64(7, velo_lang_struct_get_cell(keep, 0).as.i);
    velo_lang_struct_pool_free(&from);
}

/* Adoption into an empty pool takes the per-call pool's structs as they are,
 * and a rewind to a position inside the target's last older mint (its
 * count - 1, a byte position) reclaims the adopted structs, keeping the
 * mints before it. */
void
test_struct_pool_adopt_into_empty_and_rewind_inside_older(void)
{
    const velo_lang_struct_layout_t *L =
        velo_lang_struct_layouts_cells(&g_layouts, 1);
    TEST_ASSERT_NOT_NULL(L);
    velo_lang_struct_pool_t into = {0};
    velo_lang_struct_pool_t from = {0};
    struct velo_lang_struct *made[40];
    for (int k = 0; k < 40; k++) {
        made[k] = velo_lang_struct_new(&from, L);
        TEST_ASSERT_NOT_NULL(made[k]);
        velo_lang_struct_set_cell(
            made[k], 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(k)));
    }
    const size_t minted = from.count;
    velo_lang_struct_pool_adopt(&into, &from);
    TEST_ASSERT_EQUAL_size_t(minted, into.count);
    TEST_ASSERT_EQUAL_size_t(0, from.count);
    for (int k = 0; k < 40; k++) {
        TEST_ASSERT_EQUAL_INT64(k, velo_lang_struct_get_cell(made[k], 0).as.i);
    }
    velo_lang_struct_pool_rewind(&into, 0);
    TEST_ASSERT_EQUAL_size_t(0, into.count);

    struct velo_lang_struct *older[3];
    for (int k = 0; k < 3; k++) {
        older[k] = velo_lang_struct_new(&into, L);
        TEST_ASSERT_NOT_NULL(older[k]);
        velo_lang_struct_set_cell(
            older[k], 0,
            velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(100 + k)));
    }
    const size_t mark = into.count - 1;
    for (int k = 0; k < 40; k++) {
        TEST_ASSERT_NOT_NULL(velo_lang_struct_new(&from, L));
    }
    velo_lang_struct_pool_adopt(&into, &from);
    TEST_ASSERT_TRUE(into.count > mark + 1);
    velo_lang_struct_pool_rewind(&into, mark);
    TEST_ASSERT_EQUAL_size_t(mark, into.count);
    TEST_ASSERT_EQUAL_INT64(100, velo_lang_struct_get_cell(older[0], 0).as.i);
    TEST_ASSERT_EQUAL_INT64(101, velo_lang_struct_get_cell(older[1], 0).as.i);
    struct velo_lang_struct *again = velo_lang_struct_new(&into, L);
    TEST_ASSERT_NOT_NULL(again);
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_NONE,
        VELO_LANG_CELL_TAG_READ(velo_lang_struct_get_cell(again, 0)));
    velo_lang_struct_pool_free(&into);
    velo_lang_struct_pool_free(&from);
}

/* gitea #1791: an adoption keeps the joined pool's current chunk's room as
 * its chunk behind, and a per-call pool lent it at its call's entry fills
 * it, so a call that keeps one struct per pass, behind a rewind to a mark
 * taken after the adoption, adopts nothing and reserves nothing new; a
 * rewind to a mark before the chunk forgets it. */
void
test_struct_pool_lend_fills_the_room_behind(void)
{
    const velo_lang_struct_layout_t *L =
        velo_lang_struct_layouts_cells(&g_layouts, 1);
    TEST_ASSERT_NOT_NULL(L);
    /* Into a second chunk, roomy enough for three more (redzones too). */
    while (g_structs.cap < 384) {
        TEST_ASSERT_NOT_NULL(velo_lang_struct_new(&g_structs, L));
    }
    velo_lang_struct_pool_t from = {0};
    TEST_ASSERT_NOT_NULL(velo_lang_struct_new(&from, L));
    velo_lang_struct_pool_adopt(&g_structs, &from);
    TEST_ASSERT_NOT_NULL(g_structs.behind); /* that chunk, with its room */
    const size_t mark = g_structs.count;
    const size_t cap = g_structs.cap + from.cap;
    struct velo_lang_struct *kept[3];
    for (int call = 0; call < 3; call++) {
        velo_lang_struct_pool_lend(&from, &g_structs);
        kept[call] = velo_lang_struct_new_lent(&from, L);
        TEST_ASSERT_NOT_NULL(kept[call]);
        TEST_ASSERT_EQUAL_PTR(&from, kept[call]->owner);
        velo_lang_struct_set_cell(
            kept[call], 0,
            velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(call + 1)));
        TEST_ASSERT_EQUAL_size_t(0, from.count); /* nothing of its own */
        velo_lang_struct_pool_adopt(&g_structs, &from);
        velo_lang_struct_pool_rewind(&g_structs, mark);
        TEST_ASSERT_NOT_NULL(g_structs.behind); /* the mark lies past it */
    }
    TEST_ASSERT_EQUAL_size_t(cap, g_structs.cap + from.cap);
    for (int call = 0; call < 3; call++) {
        TEST_ASSERT_EQUAL_INT64(call + 1,
                                velo_lang_struct_get_cell(kept[call], 0).as.i);
    }
    velo_lang_struct_pool_lend(&from, NULL);
    TEST_ASSERT_NULL(from.behind);
    velo_lang_struct_pool_rewind(&g_structs, 0);
    TEST_ASSERT_NULL(g_structs.behind);
    velo_lang_struct_pool_free(&from);
}

/* A view minted past the mark over a base minted before it borrows the base's
 * block: the rewind frees the view alone and the base's data is intact. */
void
test_array_view_past_mark_is_freed_alone(void)
{
    struct velo_lang_array *base = mint_array(5);
    size_t mark = g_arrays.count;
    int64_t shape[2] = {2, 2};
    struct velo_lang_array *view =
        velo_lang_array_reshape(&g_arrays, base, shape, 2);
    TEST_ASSERT_NOT_NULL(view);
    TEST_ASSERT_EQUAL_PTR(base->data, view->data);

    velo_lang_array_pool_rewind(&g_arrays, mark);
    TEST_ASSERT_EQUAL_size_t(mark, g_arrays.count);
    TEST_ASSERT_EQUAL_PTR(base, g_arrays.items[0]);
    TEST_ASSERT_TRUE(5.0 == ((double *)base->data)[0]);
}

/* ---- the bundled scope mark ---------------------------------------------- */

static unsigned
refs(const velo_future_t *f)
{
    return (unsigned)atomic_load(&f->rc.refcount);
}

void
test_scope_mark_and_rewind_cover_all_eight_pools(void)
{
    mint_one_of_each(0);
    velo_future_t *before = velo_lang_future_new(&g_futures);
    TEST_ASSERT_NOT_NULL(before);

    velo_lang_scope_mark_t mark = velo_lang_scope_mark(&g_pools);
    TEST_ASSERT_EQUAL_size_t(1, mark.string);
    TEST_ASSERT_EQUAL_size_t(1, mark.array);
    TEST_ASSERT_EQUAL_size_t(1, mark.futures);

    mint_one_of_each(1);
    mint_one_of_each(2);
    velo_future_t *pending = velo_lang_future_new(&g_futures);
    velo_future_t *settled = velo_lang_future_new(&g_futures);
    TEST_ASSERT_NOT_NULL(pending);
    TEST_ASSERT_NOT_NULL(settled);
    velo_future_acquire(pending);
    velo_future_acquire(settled);
    int payload = 1;
    TEST_ASSERT_TRUE(velo_promise_fulfill(settled, &payload, sizeof payload));

    velo_lang_scope_rewind(&g_pools, &mark);
    assert_survivors(1);
    /* The future pool kept its pending cell above the mark and released the
     * settled one: settled-only, through the bundle too. */
    TEST_ASSERT_EQUAL_size_t(2, g_futures.count);
    TEST_ASSERT_EQUAL_PTR(before, g_futures.items[0]);
    TEST_ASSERT_EQUAL_PTR(pending, g_futures.items[1]);
    TEST_ASSERT_EQUAL_UINT(2, refs(pending));
    TEST_ASSERT_EQUAL_UINT(1, refs(settled));

    velo_future_release(pending);
    velo_future_release(settled);
}

void
test_scope_rewind_skips_null_pools_and_null_args(void)
{
    velo_lang_scope_pools_t partial = {.string = &g_strings};
    mint_one_of_each(0);
    velo_lang_scope_mark_t mark = velo_lang_scope_mark(&partial);
    TEST_ASSERT_EQUAL_size_t(1, mark.string);
    TEST_ASSERT_EQUAL_size_t(SIZE_MAX, mark.list); /* NULL member: unset */
    mint_one_of_each(1);
    velo_lang_scope_rewind(&partial, &mark);
    TEST_ASSERT_EQUAL_size_t(1, g_strings.count);
    TEST_ASSERT_EQUAL_size_t(2, g_lists.count); /* not in the bundle */

    velo_lang_scope_rewind(NULL, &mark);
    velo_lang_scope_rewind(&g_pools, NULL);
    velo_lang_scope_mark_t none = velo_lang_scope_mark(NULL);
    TEST_ASSERT_EQUAL_size_t(SIZE_MAX, none.futures);

    /* The UNSET mark (S2's never-marked slot) rewinds nothing. */
    velo_lang_scope_mark_t unset = velo_lang_scope_mark_unset();
    TEST_ASSERT_EQUAL_size_t(SIZE_MAX, unset.string);
    TEST_ASSERT_EQUAL_size_t(SIZE_MAX, unset.futures);
    velo_lang_scope_rewind(&g_pools, &unset);
    TEST_ASSERT_EQUAL_size_t(1, g_strings.count);
    TEST_ASSERT_EQUAL_size_t(2, g_lists.count);
    TEST_ASSERT_EQUAL_size_t(2, g_arrays.count);
}

/* ---- the per-frame, depth-indexed slot table ----------------------------- */

void
test_slots_start_unset_and_an_unset_rewind_is_a_no_op(void)
{
    velo_lang_scope_mark_t storage[3];
    memset(storage, 0, sizeof storage); /* a zero mark would rewind to 0 */
    velo_lang_scope_slots_t slots;
    velo_lang_scope_slots_init(&slots, storage, 3);
    TEST_ASSERT_EQUAL_size_t(3, slots.count);

    mint_one_of_each(0);
    mint_one_of_each(1);
    TEST_ASSERT_TRUE(velo_lang_scope_slots_rewind(&slots, 2, &g_pools));
    assert_survivors(2);
}

void
test_slots_nest_by_depth_and_rewind_to_the_entry_mark_every_pass(void)
{
    velo_lang_scope_mark_t storage[2];
    velo_lang_scope_slots_t slots;
    velo_lang_scope_slots_init(&slots, storage, 2);

    mint_one_of_each(0); /* outer value, before both loops */
    TEST_ASSERT_TRUE(velo_lang_scope_slots_mark(&slots, 0, &g_pools));
    for (int outer = 0; outer < 3; outer++) {
        mint_one_of_each(1); /* the outer iteration's own temporary */
        TEST_ASSERT_TRUE(velo_lang_scope_slots_mark(&slots, 1, &g_pools));
        for (int inner = 0; inner < 4; inner++) {
            mint_one_of_each(2);
            mint_one_of_each(3);
            /* the inner iteration's exit edge */
            TEST_ASSERT_TRUE(velo_lang_scope_slots_rewind(&slots, 1, &g_pools));
            assert_survivors(2); /* outer value + outer temporary */
        }
        /* the outer iteration's exit edge */
        TEST_ASSERT_TRUE(velo_lang_scope_slots_rewind(&slots, 0, &g_pools));
        assert_survivors(1);
    }
    /* The slot is never popped: rewinding depth 0 again is still a rewind to
     * the loop-entry mark, and a no-op with nothing new minted. */
    TEST_ASSERT_TRUE(velo_lang_scope_slots_rewind(&slots, 0, &g_pools));
    assert_survivors(1);
}

void
test_slots_reject_out_of_range_depth_and_null(void)
{
    velo_lang_scope_mark_t storage[1];
    velo_lang_scope_slots_t slots;
    velo_lang_scope_slots_init(&slots, storage, 1);
    mint_one_of_each(0);
    TEST_ASSERT_FALSE(velo_lang_scope_slots_mark(&slots, 1, &g_pools));
    TEST_ASSERT_FALSE(velo_lang_scope_slots_rewind(&slots, 1, &g_pools));
    TEST_ASSERT_FALSE(velo_lang_scope_slots_mark(NULL, 0, &g_pools));
    TEST_ASSERT_FALSE(velo_lang_scope_slots_rewind(NULL, 0, &g_pools));
    assert_survivors(1);

    velo_lang_scope_slots_t empty;
    velo_lang_scope_slots_init(&empty, NULL, 4); /* no storage: no slots */
    TEST_ASSERT_EQUAL_size_t(0, empty.count);
    TEST_ASSERT_FALSE(velo_lang_scope_slots_mark(&empty, 0, &g_pools));
    velo_lang_scope_slots_init(NULL, storage, 1);
}

/* An append's buffer (velo_lang_string_append) lives in the string that owns
 * it: a rewind that frees that string closes the tail, one short of it keeps
 * the tail, and an appended string outlives nothing it points into. */
void
test_string_append_tail_rewinds(void)
{
    struct velo_lang_string *lit = velo_lang_string_new(&g_strings, "ab", 2);
    struct velo_lang_string *piece = velo_lang_string_new(&g_strings, "c", 1);
    TEST_ASSERT_NOT_NULL(lit);
    TEST_ASSERT_NOT_NULL(piece);
    size_t before = g_strings.count;
    /* The first append copies exactly and the second doubles: the third
     * shares that buffer. */
    struct velo_lang_string *a =
        velo_lang_string_append(&g_strings, lit, piece);
    struct velo_lang_string *b = velo_lang_string_append(&g_strings, a, piece);
    struct velo_lang_string *c = velo_lang_string_append(&g_strings, b, piece);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_PTR(velo_lang_str_bytes(b), velo_lang_str_bytes(c));
    TEST_ASSERT_EQUAL_MEMORY("abccc", velo_lang_str_bytes(c), 6);
    TEST_ASSERT_EQUAL_UINT(3, velo_lang_str_len(a));
    TEST_ASSERT_EQUAL_UINT(4, velo_lang_str_len(b));

    /* The second string to extend one value copies, and the first keeps its
     * bytes. */
    struct velo_lang_string *fork = velo_lang_string_append(&g_strings, b, lit);
    TEST_ASSERT_NOT_EQUAL(velo_lang_str_bytes(b), velo_lang_str_bytes(fork));
    TEST_ASSERT_EQUAL_MEMORY("abccc", velo_lang_str_bytes(c), 5);
    TEST_ASSERT_EQUAL_MEMORY("abccab", velo_lang_str_bytes(fork), 7);

    /* The byte past an old string is not a terminator; cstr copies. */
    TEST_ASSERT_EQUAL_STRING("abcc", velo_lang_string_cstr(&g_strings, b));
    TEST_ASSERT_EQUAL_PTR(velo_lang_str_bytes(fork),
                          velo_lang_string_cstr(&g_strings, fork));

    /* C may keep that pointer: the tail ending it closed, so the next
     * append onto it copies. */
    struct velo_lang_string *kept =
        velo_lang_string_append(&g_strings, fork, piece);
    TEST_ASSERT_NOT_NULL(kept);
    TEST_ASSERT_NOT_EQUAL(velo_lang_str_bytes(fork), velo_lang_str_bytes(kept));

    size_t mark = g_strings.count;
    TEST_ASSERT_NOT_NULL(velo_lang_string_new(&g_strings, "x", 1));
    velo_lang_string_pool_rewind(&g_strings, mark);
    TEST_ASSERT_NOT_NULL(
        g_strings.tails[0].limit); /* the rewind stopped short */

    velo_lang_string_pool_rewind(&g_strings, before);
    TEST_ASSERT_NULL(g_strings.tails[0].limit); /* it freed the tail's buffer */
}

/* gitea #1407: an append that outgrows its buffer closes the buffer's spent
 * tail, which would otherwise hold one of the pool's few open tails. */
void
test_string_append_that_doubles_closes_the_spent_tail(void)
{
    struct velo_lang_string *lit = velo_lang_string_new(&g_strings, "a", 1);
    struct velo_lang_string *piece = velo_lang_string_new(&g_strings, "p", 1);
    struct velo_lang_string *s =
        velo_lang_string_append(&g_strings, lit, piece);
    TEST_ASSERT_NOT_NULL(s);
    const char *spent = velo_lang_str_bytes(s) + 2;
    TEST_ASSERT_EQUAL_PTR(spent, g_strings.tails[0].at); /* exact: no room */
    struct velo_lang_string *t = velo_lang_string_append(&g_strings, s, piece);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_NOT_EQUAL(velo_lang_str_bytes(s), velo_lang_str_bytes(t));
    for (int i = 0; i < VELO_CONFIG_APPEND_TAILS; i++) {
        TEST_ASSERT_TRUE(g_strings.tails[i].limit == NULL ||
                         g_strings.tails[i].at != spent);
    }
    TEST_ASSERT_NULL(g_strings.tails[1].limit); /* the new one alone */
    TEST_ASSERT_EQUAL_STRING_LEN("app", velo_lang_str_bytes(t), 3);
}

/* gitea #1407: accumulators appended to in turn each extend their own buffer
 * while there are no more of them than open tails; one more evicts the least
 * recently used, whose next append copies, with the same bytes. A rewind
 * closes only the tails whose buffers it frees. */
void
test_string_interleaved_appends_each_keep_a_tail(void)
{
    enum { N = VELO_CONFIG_APPEND_TAILS };
    struct velo_lang_string *piece = velo_lang_string_new(&g_strings, "p", 1);
    struct velo_lang_string *acc[N + 1];
    for (int i = 0; i <= N; i++) {
        char c = (char)('a' + i);
        acc[i] = velo_lang_string_new(&g_strings, &c, 1);
        TEST_ASSERT_NOT_NULL(acc[i]);
    }
    /* a first append copies exactly, the next doubles: room for three */
    for (int warm = 0; warm < 2; warm++) {
        for (int i = 0; i < N; i++) {
            acc[i] = velo_lang_string_append(&g_strings, acc[i], piece);
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < N; i++) {
            struct velo_lang_string *next =
                velo_lang_string_append(&g_strings, acc[i], piece);
            TEST_ASSERT_NOT_NULL(next);
            TEST_ASSERT_EQUAL_PTR(velo_lang_str_bytes(acc[i]),
                                  velo_lang_str_bytes(next));
            acc[i] = next;
        }
    }
    /* acc[0] extended once more, so acc[1]'s is the least recently used */
    acc[0] = velo_lang_string_append(&g_strings, acc[0], piece);
    size_t mark = g_strings.count;
    acc[N] = velo_lang_string_append(&g_strings, acc[N], piece);
    bool open0 = false;
    bool open1 = false;
    for (int i = 0; i < N; i++) {
        const char *at = g_strings.tails[i].at;
        open0 = open0 || at == velo_lang_str_bytes(acc[0]) + 6;
        open1 = open1 || at == velo_lang_str_bytes(acc[1]) + 5;
    }
    TEST_ASSERT_TRUE(open0);
    TEST_ASSERT_FALSE(open1);
    struct velo_lang_string *copied =
        velo_lang_string_append(&g_strings, acc[1], piece);
    TEST_ASSERT_NOT_NULL(copied);
    TEST_ASSERT_NOT_EQUAL(velo_lang_str_bytes(acc[1]),
                          velo_lang_str_bytes(copied));
    TEST_ASSERT_EQUAL_STRING_LEN("bppppp", velo_lang_str_bytes(copied), 6);
    TEST_ASSERT_EQUAL_UINT(6, velo_lang_str_len(copied));

    /* The rewind frees acc[N]'s and the copy's buffers: those tails close,
     * acc[N - 1]'s (opened before the mark; the copy evicted acc[2]'s)
     * stays. */
    velo_lang_string_pool_rewind(&g_strings, mark);
    struct velo_lang_string *kept =
        velo_lang_string_append(&g_strings, acc[N - 1], piece);
    TEST_ASSERT_EQUAL_PTR(velo_lang_str_bytes(acc[N - 1]),
                          velo_lang_str_bytes(kept));
    char want[] = "?ppppp";
    want[0] = (char)('a' + N - 1);
    TEST_ASSERT_EQUAL_STRING_LEN(want, velo_lang_str_bytes(kept), 6);
    TEST_ASSERT_EQUAL_UINT(6, velo_lang_str_len(kept));
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_TRUE(g_strings.tails[i].limit == NULL ||
                         g_strings.tails[i].item < mark);
    }
}

/* gitea #1300: adopting a per-call pool closes ITS tail and leaves the
 * adopting pool's open: the next append there still extends in place, and a
 * rewind that frees the buffer's owner still closes it. */
void
test_string_adopt_keeps_the_open_tail(void)
{
    struct velo_lang_string *lit = velo_lang_string_new(&g_strings, "ab", 2);
    struct velo_lang_string *piece = velo_lang_string_new(&g_strings, "c", 1);
    TEST_ASSERT_NOT_NULL(lit);
    TEST_ASSERT_NOT_NULL(piece);
    size_t before = g_strings.count;
    struct velo_lang_string *a =
        velo_lang_string_append(&g_strings, lit, piece);
    struct velo_lang_string *b = velo_lang_string_append(&g_strings, a, piece);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_NOT_NULL(g_strings.tails[0].limit);

    velo_lang_string_pool_t from;
    memset(&from, 0, sizeof from);
    struct velo_lang_string *f = velo_lang_string_new(&from, "f", 1);
    TEST_ASSERT_NOT_NULL(velo_lang_string_append(&from, f, piece));
    TEST_ASSERT_NOT_NULL(from.tails[0].limit);
    TEST_ASSERT_TRUE(velo_lang_string_pool_adopt(&g_strings, &from, 0));
    TEST_ASSERT_NULL(from.tails[0].limit);
    TEST_ASSERT_NOT_NULL(g_strings.tails[0].limit);

    struct velo_lang_string *c = velo_lang_string_append(&g_strings, b, piece);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_PTR(velo_lang_str_bytes(b), velo_lang_str_bytes(c));
    TEST_ASSERT_EQUAL_MEMORY("abccc", velo_lang_str_bytes(c), 6);

    velo_lang_string_pool_rewind(&g_strings, before);
    TEST_ASSERT_NULL(g_strings.tails[0].limit);
    velo_lang_string_pool_free(&from);
}

/* gitea #1756 S2: adopting a frame's strings from @p mark up keeps open a
 * tail below the mark that no moving string shares (an outer frame's buffer
 * appended to around an inner call): its next append still extends in
 * place. A tail a moving string extended, or one a moving string owns,
 * closes. */
void
test_string_partial_adopt_keeps_an_outer_tail(void)
{
    velo_lang_string_pool_t from;
    memset(&from, 0, sizeof from);
    struct velo_lang_string *piece = velo_lang_string_new(&g_strings, "c", 1);
    struct velo_lang_string *lit = velo_lang_string_new(&from, "ab", 2);
    TEST_ASSERT_NOT_NULL(piece);
    TEST_ASSERT_NOT_NULL(lit);
    struct velo_lang_string *a = velo_lang_string_append(&from, lit, piece);
    struct velo_lang_string *b = velo_lang_string_append(&from, a, piece);
    TEST_ASSERT_NOT_NULL(b);
    /* an inner frame's region: its own strings only */
    size_t mark = from.count;
    TEST_ASSERT_NOT_NULL(velo_lang_string_new(&from, "inner", 5));
    TEST_ASSERT_TRUE(velo_lang_string_pool_adopt(&g_strings, &from, mark));
    TEST_ASSERT_EQUAL_size_t(mark, from.count);
    TEST_ASSERT_NOT_NULL(from.tails[0].limit);
    struct velo_lang_string *c = velo_lang_string_append(&from, b, piece);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_PTR(velo_lang_str_bytes(b), velo_lang_str_bytes(c));
    TEST_ASSERT_EQUAL_MEMORY("abccc", velo_lang_str_bytes(c), 6);

    /* an inner frame that extends the outer buffer: the extension moves, so
     * the tail closes and the next append copies */
    mark = from.count;
    struct velo_lang_string *d = velo_lang_string_append(&from, c, piece);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(velo_lang_string_pool_adopt(&g_strings, &from, mark));
    for (int i = 0; i < VELO_CONFIG_APPEND_TAILS; i++) {
        TEST_ASSERT_NULL(from.tails[i].limit);
    }
    velo_lang_string_pool_rewind(&g_strings, 0);
    velo_lang_string_pool_free(&from);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_value_pool_rewinds_free_past_mark_keep_below);
    RUN_TEST(test_string_pool_place_keeps_one_past_the_mark);
    RUN_TEST(test_value_pool_rewind_to_zero_empties_and_keeps_the_array);
    RUN_TEST(test_value_pool_rewinds_are_null_safe);
    RUN_TEST(test_array_view_past_mark_is_freed_alone);
    RUN_TEST(test_struct_pool_rewind_reuses_the_arena);
    RUN_TEST(test_struct_pool_adopt_joins_and_trades_spares);
    RUN_TEST(test_struct_pool_adopt_into_empty_and_rewind_inside_older);
    RUN_TEST(test_struct_pool_lend_fills_the_room_behind);
    RUN_TEST(test_scope_mark_and_rewind_cover_all_eight_pools);
    RUN_TEST(test_scope_rewind_skips_null_pools_and_null_args);
    RUN_TEST(test_slots_start_unset_and_an_unset_rewind_is_a_no_op);
    RUN_TEST(test_slots_nest_by_depth_and_rewind_to_the_entry_mark_every_pass);
    RUN_TEST(test_slots_reject_out_of_range_depth_and_null);
    RUN_TEST(test_string_append_tail_rewinds);
    RUN_TEST(test_string_adopt_keeps_the_open_tail);
    RUN_TEST(test_string_partial_adopt_keeps_an_outer_tail);
    RUN_TEST(test_string_interleaved_appends_each_keep_a_tail);
    RUN_TEST(test_string_append_that_doubles_closes_the_spent_tail);
    return UNITY_END();
}
