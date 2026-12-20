/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_keyed_counts.c
 * @brief The VM keyed containers' dunder COUNT rule (gitea #391), at the
 *        set.c / dict.c layer: how many times a struct element's `__hash__` /
 *        `__eq__` callback runs, and on which arguments.
 *
 * The rule, identical on the C backend: `__hash__` EXACTLY ONCE per add /
 * lookup / remove, on the query; `__eq__` only against a stored entry whose
 * cached hash is EQUAL, in insertion order, first match, as
 * `stored.__eq__(query)`; a resize, a remove's index rebuild and a copy
 * (the *_append_hashed entry points) run NEITHER. The codegen-parity cases
 * (tests/lang_cases/codegen/, `dunder_*`) pin it end to end on both
 * backends; these pin the one thing a program cannot isolate — that GROWTH
 * itself calls no dunder, at every capacity boundary the index crosses.
 *
 * RE-POINTED by gitea #412 S1 (DEC-412-10): the dunders reach the shared
 * probe (velo/lang/cgkeyed.h) through an EXPLICIT velo_cgkeyed_ops record
 * over 8-byte slots instead of a thread-local hook, and the containers' body
 * is the native layout -- the ASSERTIONS are unchanged. Its twin,
 * test_lang_keyed_counts_native.c, runs the same assertions against the
 * entry points the emitted C calls; a bug inside the ONE probe makes both
 * backends agree on a wrong trace, so these two are the probe's teeth.
 */

#include <math.h> /* HUGE_VAL */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (a failing kind's message) */
#include <string.h>

#include "velo/arena.h" /* velo_arena_used (a list's cells) */
#include "velo/lang/cgkeyed.h"
#include "velo/lang/cgstr.h" /* velo_cgstr (a str slot read back) */
#include "velo/lang/dict.h"
#include "velo/lang/int_ops.h" /* velo_lang_hash_bytes (the str-key hash) */
#include "velo/lang/list.h"    /* the list body (S3c-2) */
#include "velo/lang/native.h"  /* the native arg views (#72 S5) */
#include "velo/lang/set.h"
#include "velo/lang/slot.h" /* the shared value slot codec (S3c-1) */
#include "velo/lang/string.h" /* a str slot's embedded body (#533 S2); velo_lang_string_new (S3) */
#include "velo/lang/struct.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h"

#include "unity.h"

static velo_lang_struct_pool_t g_structs;
/* The decl-less all-cell layout the hand-minted structs are stamped with
 * (gitea #560 S2). */
static velo_lang_struct_layouts_t g_layouts;
static velo_lang_set_pool_t g_sets;
static velo_lang_dict_pool_t g_dicts;

/* The counting hook. hash(x) = x / g_hash_div, so a divisor of 1 gives every
 * element its own hash and a huge one makes them all collide. Each eq call
 * records its (self, other) pair, so the argument ORDER is checked too. */
static int g_hashes;
static int g_eqs;
static int64_t g_hash_div;
static int64_t g_eq_self[64];
static int64_t g_eq_other[64];

static bool
count_hash(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    const struct velo_lang_struct *s =
        (const struct velo_lang_struct *)(uintptr_t)slot;
    g_hashes++;
    *out = velo_lang_struct_get_cell(s, 0).as.i / g_hash_div;
    return true;
}

static bool
count_eq(void *ctx, int64_t stored, int64_t query, bool *out)
{
    (void)ctx;
    const struct velo_lang_struct *a =
        (const struct velo_lang_struct *)(uintptr_t)stored;
    const struct velo_lang_struct *b =
        (const struct velo_lang_struct *)(uintptr_t)query;
    if (g_eqs < 64) {
        g_eq_self[g_eqs] = velo_lang_struct_get_cell(a, 0).as.i;
        g_eq_other[g_eqs] = velo_lang_struct_get_cell(b, 0).as.i;
    }
    g_eqs++;
    *out = velo_lang_struct_get_cell(a, 0).as.i ==
           velo_lang_struct_get_cell(b, 0).as.i;
    return true;
}

/* The explicit keyed-ops record every call below passes (the VM builds the
 * same shape over its sub-VM callbacks, vm_keyed_open). */
static const velo_cgkeyed_ops g_ops = {count_hash, count_eq, NULL};

void
setUp(void)
{
    memset(&g_structs, 0, sizeof g_structs);
    memset(&g_layouts, 0, sizeof g_layouts);
    memset(&g_sets, 0, sizeof g_sets);
    memset(&g_dicts, 0, sizeof g_dicts);
    g_hashes = 0;
    g_eqs = 0;
    g_hash_div = 1;
}

void
tearDown(void)
{
    velo_lang_struct_pool_free(&g_structs);
    velo_lang_struct_layouts_free(&g_layouts);
    velo_lang_set_pool_free(&g_sets);
    velo_lang_dict_pool_free(&g_dicts);
}

/* A one-field struct value holding @p x. */
static velo_lang_value_t
elem(int64_t x)
{
    struct velo_lang_struct *s = velo_lang_struct_new(
        &g_structs, velo_lang_struct_layouts_cells(&g_layouts, 1));
    TEST_ASSERT_NOT_NULL(s);
    velo_lang_struct_set_cell(
        s, 0, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(x)));
    return velo_lang_struct_value(s);
}

/* elem(@p x) as the cell a sum slot holds. */
static velo_lang_cell_t
elem_cell(int64_t x)
{
    return velo_lang_cell_make(VELO_LANG_STRUCT, elem(x));
}

static struct velo_lang_set *
struct_set(void)
{
    struct velo_lang_set *s = velo_lang_set_new(&g_sets);
    TEST_ASSERT_NOT_NULL(s);
    s->elem_kind = VELO_LT_STRUCT;
    return s;
}

static struct velo_lang_dict *
struct_dict(void)
{
    /* int values (gitea #72 S5: a bare value goes into a bare-stamped
     * column; the cell column is test_dict_sum_values_ride_cells') */
    struct velo_lang_dict *d =
        velo_lang_dict_new(&g_dicts, VELO_LT_STRUCT, VELO_LT_INT);
    TEST_ASSERT_NOT_NULL(d);
    return d;
}

/* 100 distinct adds cross the index's 8 -> 16 -> ... -> 256 resizes; every
 * resize re-places the entries from their CACHED hashes, so the count is the
 * number of adds — the old rehash-through-the-hook made 8 adds cost 21. */
static void
test_set_growth_hashes_once_per_add(void)
{
    struct velo_lang_set *s = struct_set();
    for (int64_t i = 0; i < 100; i++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(s, elem(i), &g_ops));
        TEST_ASSERT_EQUAL_INT((int)i + 1, g_hashes);
    }
    TEST_ASSERT_EQUAL_INT(0, g_eqs); /* distinct hashes: never compared */
    TEST_ASSERT_EQUAL_size_t(100, velo_lang_set_count(s));
}

/* DISTINCT hashes that share a probe CHAIN never compare: 0, 8 and 16 all
 * home to slot 0 of the 8-slot index, so a probe for 16 walks past 0 and 8
 * -- and must skip both on the cached hash alone. The case the count rule's
 * "only an EQUAL cached hash" exists for; every-element comparison passes
 * every collision test above and fails only this. */
static void
test_set_distinct_hashes_sharing_a_chain_never_compare(void)
{
    struct velo_lang_set *s = struct_set();
    const int64_t x[3] = {0, 8, 16};
    for (int k = 0; k < 3; k++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(s, elem(x[k]), &g_ops));
    }
    TEST_ASSERT_EQUAL_INT(3, g_hashes);
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    TEST_ASSERT_TRUE(velo_lang_set_contains(s, elem(16), &g_ops));
    TEST_ASSERT_EQUAL_INT(4, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs); /* only 16 itself */
    TEST_ASSERT_EQUAL_INT64(16, g_eq_self[0]);
}

/* All-colliding elements: the n-th add compares against the n-1 stored ones,
 * in insertion order, stored first — independent of where the index's
 * capacity happens to be. */
static void
test_set_collisions_compare_in_insertion_order(void)
{
    g_hash_div = 1000; /* every x below 1000 hashes to 0 */
    struct velo_lang_set *s = struct_set();
    for (int64_t i = 0; i < 6; i++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(s, elem(i), &g_ops));
    }
    TEST_ASSERT_EQUAL_INT(6, g_hashes);
    TEST_ASSERT_EQUAL_INT(0 + 1 + 2 + 3 + 4 + 5, g_eqs);
    /* The 6th add (query 5) compared as stored.__eq__(query), in insertion
     * order: records 0..9 belong to adds 2-5 (1+2+3+4), so its five are
     * records 10..14 — (0,5) (1,5) (2,5) (3,5) (4,5). */
    for (int k = 0; k < 5; k++) {
        TEST_ASSERT_EQUAL_INT64(k, g_eq_self[10 + k]);
        TEST_ASSERT_EQUAL_INT64(5, g_eq_other[10 + k]);
    }
    g_hashes = 0;
    g_eqs = 0;
    TEST_ASSERT_TRUE(velo_lang_set_contains(s, elem(3), &g_ops));
    TEST_ASSERT_EQUAL_INT(1, g_hashes);
    TEST_ASSERT_EQUAL_INT(4, g_eqs); /* 0, 1, 2 miss; 3 matches and stops */
}

/* The order survives the index GROWTH: 12 colliding adds cross 8 -> 16, and
 * a miss then compares all twelve in insertion order — and again after a
 * remove (the survivors, still in order). A reversed rehash would keep every
 * count and break only this. */
static void
test_set_collision_order_survives_resize_and_rebuild(void)
{
    g_hash_div = 1000;
    struct velo_lang_set *s = struct_set();
    for (int64_t i = 0; i < 12; i++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(s, elem(i), &g_ops));
    }
    g_eqs = 0;
    TEST_ASSERT_FALSE(velo_lang_set_contains(s, elem(500), &g_ops));
    TEST_ASSERT_EQUAL_INT(12, g_eqs);
    for (int k = 0; k < 12; k++) {
        TEST_ASSERT_EQUAL_INT64(k, g_eq_self[k]);
    }
    TEST_ASSERT_TRUE(velo_lang_set_remove(s, elem(4), &g_ops));
    g_eqs = 0;
    TEST_ASSERT_FALSE(velo_lang_set_contains(s, elem(500), &g_ops));
    TEST_ASSERT_EQUAL_INT(11, g_eqs);
    for (int k = 0; k < 11; k++) {
        TEST_ASSERT_EQUAL_INT64(k < 4 ? k : k + 1, g_eq_self[k]);
    }
}

/* A remove re-stores the index entries of the side it moves by probing
 * them one by one (gitea #1048), in the order that never stores a position
 * another entry still holds: descending for the front side, ascending for
 * the back. An ascending front walk swaps two entries of one chain, so a
 * miss then compares them out of insertion order; every count still holds.
 * (A descending back walk would need a later entry inside an earlier one's
 * probe run, which linear probing with backward shift does not make: the
 * back remove here is coverage, not a pin of that order.) */
static void
test_set_collision_order_survives_a_remove_on_either_side(void)
{
    g_hash_div = 1000;
    for (int side = 0; side < 2; side++) {
        struct velo_lang_set *s = struct_set();
        for (int64_t i = 0; i < 12; i++) {
            TEST_ASSERT_TRUE(velo_lang_set_add(s, elem(i), &g_ops));
        }
        int64_t gone = side == 0 ? 2 : 9; /* the front side, then the back */
        TEST_ASSERT_TRUE(velo_lang_set_remove(s, elem(gone), &g_ops));
        g_eqs = 0;
        TEST_ASSERT_FALSE(velo_lang_set_contains(s, elem(500), &g_ops));
        TEST_ASSERT_EQUAL_INT(11, g_eqs);
        for (int k = 0; k < 11; k++) {
            TEST_ASSERT_EQUAL_INT64(k < gone ? k : k + 1, g_eq_self[k]);
        }
    }
}

/* The dict twin of the resize-order pin. */
static void
test_dict_collision_order_survives_resize(void)
{
    g_hash_div = 1000;
    struct velo_lang_dict *d = struct_dict();
    for (int64_t i = 0; i < 12; i++) {
        TEST_ASSERT_TRUE(
            velo_lang_dict_set(d, elem(i), velo_lang_int(i), &g_ops));
    }
    g_eqs = 0;
    TEST_ASSERT_TRUE(velo_lang_dict_find(d, elem(500), &g_ops) < 0);
    TEST_ASSERT_EQUAL_INT(12, g_eqs);
    for (int k = 0; k < 12; k++) {
        TEST_ASSERT_EQUAL_INT64(k, g_eq_self[k]);
    }
}

/* remove hashes the query once; re-storing the moved side's index entries
 * reads their cached hashes and calls nothing. */
static void
test_set_remove_runs_no_further_dunder(void)
{
    struct velo_lang_set *s = struct_set();
    for (int64_t i = 0; i < 20; i++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(s, elem(i), &g_ops));
    }
    g_hashes = 0;
    g_eqs = 0;
    TEST_ASSERT_TRUE(velo_lang_set_remove(s, elem(7), &g_ops));
    TEST_ASSERT_EQUAL_INT(1, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
    TEST_ASSERT_EQUAL_size_t(19, velo_lang_set_count(s));
    /* the index still finds a survivor, with one hash + one eq */
    TEST_ASSERT_TRUE(velo_lang_set_contains(s, elem(19), &g_ops));
    TEST_ASSERT_EQUAL_INT(2, g_hashes);
    TEST_ASSERT_EQUAL_INT(2, g_eqs);
}

/* A copy carries each entry's cached hash (velo_lang_set_append_hashed, the
 * crossing copy's entry point) and runs no dunder at all; the copy is then
 * probed by the cached hash it was given. */
static void
test_set_copy_carries_hashes(void)
{
    struct velo_lang_set *src = struct_set();
    for (int64_t i = 0; i < 40; i++) {
        TEST_ASSERT_TRUE(velo_lang_set_add(src, elem(i), &g_ops));
    }
    g_hashes = 0;
    g_eqs = 0;
    struct velo_lang_set *dst = struct_set();
    for (size_t i = 0; i < velo_lang_set_count(src); i++) {
        TEST_ASSERT_TRUE(velo_lang_set_append_hashed(
            dst, velo_lang_set_elem_at(src, i), velo_lang_set_hash_at(src, i)));
    }
    TEST_ASSERT_EQUAL_INT(0, g_hashes);
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    TEST_ASSERT_TRUE(velo_lang_set_contains_hashed(dst, elem(33), 33, &g_ops));
    TEST_ASSERT_EQUAL_INT(0, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
}

/* The dict twin: growth, an update of an existing key, and a copy. */
static void
test_dict_growth_update_and_copy_counts(void)
{
    struct velo_lang_dict *d = struct_dict();
    for (int64_t i = 0; i < 100; i++) {
        TEST_ASSERT_TRUE(
            velo_lang_dict_set(d, elem(i), velo_lang_int(i), &g_ops));
    }
    TEST_ASSERT_EQUAL_INT(100, g_hashes);
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    TEST_ASSERT_TRUE(velo_lang_dict_set(d, elem(42), velo_lang_int(0), &g_ops));
    TEST_ASSERT_EQUAL_INT(101, g_hashes); /* ONE hash serves find + store */
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
    TEST_ASSERT_EQUAL_INT64(42, g_eq_self[0]); /* stored.__eq__(query) */
    struct velo_lang_dict *c = struct_dict();
    for (size_t i = 0; i < velo_lang_dict_count(d); i++) {
        TEST_ASSERT_TRUE(velo_lang_dict_append_hashed(
            c, velo_lang_dict_key_at(d, i), velo_lang_dict_value_at(d, i),
            velo_lang_dict_hash_at(d, i)));
    }
    TEST_ASSERT_EQUAL_INT(101, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
    TEST_ASSERT_TRUE(velo_lang_dict_find_hashed(c, elem(99), 99, &g_ops) == 99);
    TEST_ASSERT_EQUAL_INT(101, g_hashes);
    TEST_ASSERT_EQUAL_INT(2, g_eqs);
}

/* gitea #412 S2: the VM's int-like key rules ARE the shared ones the emitted
 * C's Set[int]/Dict[int, V] run (velo_cgkeyed_int_ops), so the two backends
 * hash and compare an int key identically -- every non-str scalar kind maps
 * to them, a str/bytes key to the byte rules. */
static void
test_vm_int_key_rules_are_the_shared_ones(void)
{
    const velo_lang_type_kind_t kinds[] = {
        VELO_LT_INT, VELO_LT_BOOL, VELO_LT_ENUM, VELO_LT_CHAR, VELO_LT_ANY};
    const int64_t probes[] = {0, 1, -1, 42, INT64_MIN, INT64_MAX};
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        const velo_cgkeyed_ops *ops = velo_lang_keyed_scalar_ops(kinds[k]);
        for (size_t i = 0; i < sizeof probes / sizeof probes[0]; i++) {
            int64_t h = 0;
            TEST_ASSERT_TRUE(ops->velo__hash(ops->velo__ctx, probes[i], &h));
            TEST_ASSERT_EQUAL_INT64(velo_cgkeyed_int_hash(probes[i]), h);
        }
        bool same = false;
        TEST_ASSERT_TRUE(ops->velo__eq(ops->velo__ctx, 7, 7, &same));
        TEST_ASSERT_TRUE(same);
        TEST_ASSERT_TRUE(ops->velo__eq(ops->velo__ctx, 7, 8, &same));
        TEST_ASSERT_FALSE(same);
    }
    TEST_ASSERT_TRUE(velo_lang_keyed_scalar_ops(VELO_LT_STRING)->velo__hash !=
                     velo_lang_keyed_scalar_ops(VELO_LT_INT)->velo__hash);
}

/* gitea #533 S3: the VM's str-key rules hash by velo_lang_hash_bytes and
 * compare by the span core's equality -- the SAME two functions the emitted
 * C's str-key record (cgobj.h's velo_cgkeyed_str_ops, pinned against the same
 * pair in test_lang_keyed_counts_native) calls, so a str key hashes and
 * compares identically on both backends. Probes: empty, an embedded NUL, a
 * pair differing only in the LAST byte, a pair of equal length and different
 * bytes, a prefix. */
static void
test_vm_str_key_rules_are_the_shared_ones(void)
{
    static const struct {
        const char *b;
        size_t n;
    } keys[] = {{"", 0},     {"a\0b", 3}, {"a\0c", 3},
                {"key1", 4}, {"key2", 4}, {"ab", 2},
                {"cd", 2},   {"abc", 3},  {"\xc3\xa9", 2}};
    enum { NKEYS = sizeof keys / sizeof keys[0] };
    velo_lang_string_pool_t pool = {0};
    struct velo_lang_string *strs[NKEYS];
    for (size_t i = 0; i < NKEYS; i++) {
        strs[i] = velo_lang_string_new(&pool, keys[i].b, keys[i].n);
        TEST_ASSERT_NOT_NULL(strs[i]);
    }
    const velo_lang_type_kind_t kinds[] = {VELO_LT_STRING, VELO_LT_BYTES};
    for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        const velo_cgkeyed_ops *ops = velo_lang_keyed_scalar_ops(kinds[k]);
        for (size_t i = 0; i < NKEYS; i++) {
            int64_t h = 0;
            TEST_ASSERT_TRUE(ops->velo__hash(
                ops->velo__ctx,
                (int64_t)(uintptr_t)velo_lang_string_body(strs[i]), &h));
            TEST_ASSERT_EQUAL_INT64(velo_lang_hash_bytes(keys[i].b, keys[i].n),
                                    h);
            for (size_t j = 0; j < NKEYS; j++) {
                bool same = i != j; /* the callback must overwrite it */
                TEST_ASSERT_TRUE(ops->velo__eq(
                    ops->velo__ctx,
                    (int64_t)(uintptr_t)velo_lang_string_body(strs[i]),
                    (int64_t)(uintptr_t)velo_lang_string_body(strs[j]), &same));
                TEST_ASSERT_EQUAL(i == j, same);
            }
        }
        /* equal bytes in DISTINCT objects are the same key */
        struct velo_lang_string *dup =
            velo_lang_string_new(&pool, keys[1].b, keys[1].n);
        TEST_ASSERT_NOT_NULL(dup);
        bool same = false;
        TEST_ASSERT_TRUE(ops->velo__eq(
            ops->velo__ctx, (int64_t)(uintptr_t)velo_lang_string_body(strs[1]),
            (int64_t)(uintptr_t)velo_lang_string_body(dup), &same));
        TEST_ASSERT_TRUE(same);
    }
    velo_lang_string_pool_free(&pool);
}

/* --- gitea #412 S2b: the dict VALUE column is 8-byte slots ---------------- */

/* An int-keyed dict whose values have static kind @p vk. */
static struct velo_lang_dict *
valued_dict(velo_lang_type_kind_t vk)
{
    struct velo_lang_dict *d = velo_lang_dict_new(&g_dicts, VELO_LT_INT, vk);
    TEST_ASSERT_NOT_NULL(d);
    return d;
}

/* A double's IEEE bits (the slot rule's own reinterpretation). */
static int64_t
bits_of(double x)
{
    int64_t b = 0;
    memcpy(&b, &x, sizeof b);
    return b;
}

/* A float value is its IEEE BITS in the slot, never a conversion: -0.0, an
 * infinity and a NaN carrying a payload come back bit-identical, and the load
 * rebuilds a FLOAT. A conversion (or an int cast) would lose the sign of zero
 * and the payload. */
static void
test_dict_float_values_are_their_bits(void)
{
    struct velo_lang_dict *d = valued_dict(VELO_LT_FLOAT);
    double nan_payload = 0.0;
    const int64_t nan_bits = (int64_t)0x7ff8000000000123LL;
    memcpy(&nan_payload, &nan_bits, sizeof nan_payload);
    const double vals[] = {-0.0, HUGE_VAL, nan_payload, 0.5, -2.75e300};
    const size_t n = sizeof vals / sizeof vals[0];
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(velo_lang_dict_set(d, velo_lang_int((int64_t)i),
                                            velo_lang_float(vals[i]), NULL));
    }
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_EQUAL_INT64(bits_of(vals[i]), d->values[i]);
        velo_lang_cell_t v = velo_lang_dict_value_cell_at(d, i);
        TEST_ASSERT_EQUAL_INT(VELO_LANG_FLOAT, VELO_LANG_CELL_TAG_READ(v));
        TEST_ASSERT_EQUAL_INT64(bits_of(vals[i]), bits_of(v.as.f));
    }
}

/* Every other bare kind: an int-like value is its integer (a bool 0/1, loaded
 * back as a BOOL), a struct its pointer with 0 = None (loaded back as None),
 * a heap object its pointer. No cell is minted for any of them. */
static void
test_dict_bare_values_are_their_payload(void)
{
    struct velo_lang_dict *di = valued_dict(VELO_LT_INT);
    TEST_ASSERT_TRUE(velo_lang_dict_set(di, velo_lang_int(1),
                                        velo_lang_int(INT64_MIN), NULL));
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, di->values[0]);
    TEST_ASSERT_EQUAL_INT64(INT64_MIN, velo_lang_dict_value_at(di, 0).as.i);

    struct velo_lang_dict *db = valued_dict(VELO_LT_BOOL);
    TEST_ASSERT_TRUE(
        velo_lang_dict_set(db, velo_lang_int(1), velo_lang_bool(true), NULL));
    TEST_ASSERT_TRUE(
        velo_lang_dict_set(db, velo_lang_int(2), velo_lang_bool(false), NULL));
    TEST_ASSERT_EQUAL_INT64(1, db->values[0]);
    TEST_ASSERT_EQUAL_INT64(0, db->values[1]);
    velo_lang_cell_t bt = velo_lang_dict_value_cell_at(db, 0);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, VELO_LANG_CELL_TAG_READ(bt));
    TEST_ASSERT_TRUE(bt.as.b);

    struct velo_lang_dict *ds = valued_dict(VELO_LT_STRUCT);
    velo_lang_value_t e = elem(5);
    TEST_ASSERT_TRUE(velo_lang_dict_set(ds, velo_lang_int(1), e, NULL));
    TEST_ASSERT_TRUE(
        velo_lang_dict_set(ds, velo_lang_int(2), velo_lang_none(), NULL));
    TEST_ASSERT_EQUAL_INT64((int64_t)(uintptr_t)e.as.strct, ds->values[0]);
    TEST_ASSERT_EQUAL_INT64(0, ds->values[1]);
    velo_lang_cell_t s0 = velo_lang_dict_value_cell_at(ds, 0);
    velo_lang_cell_t s1 = velo_lang_dict_value_cell_at(ds, 1);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(s0));
    TEST_ASSERT_TRUE(s0.as.strct == e.as.strct);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(s1));
}

/* A str (or bytes) slot holds the string's EMBEDDED velo_cgstr -- the very
 * pointee a native str slot holds (gitea #533 S2, DEC-533-1 (a)) -- in every
 * column: a dict's value column, a list body and the keyed KEY column of a
 * dict and a set. Read back as a velo_cgstr, it is the string's bytes and
 * length, and NULL stays 0 through both doors. A codec that kept the outer
 * object pointer (the pre-S2 slot) round-trips through itself, so only this
 * representation check sees it -- the contract S3's one shared str ops
 * record builds on. */
static void
assert_str_slot(int64_t slot, const struct velo_lang_string *s)
{
    TEST_ASSERT_EQUAL_INT64((int64_t)(uintptr_t)&s->body, slot);
    const velo_cgstr *b = (const velo_cgstr *)(uintptr_t)slot;
    TEST_ASSERT_EQUAL_INT64((int64_t)velo_lang_str_len(s), b->velo__len);
    TEST_ASSERT_EQUAL_MEMORY(velo_lang_str_bytes(s), b->velo__bytes,
                             velo_lang_str_len(s));
}

static void
test_str_slots_hold_the_native_body(void)
{
    velo_lang_string_pool_t sp = {0};
    struct velo_lang_string *s = velo_lang_string_new(&sp, "a\0b", 3);
    struct velo_lang_string *t = velo_lang_string_new(&sp, "key", 3);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_NOT_NULL(t);

    /* The dict VALUE column (velo_lang_slot_of / _value). */
    struct velo_lang_dict *dv = valued_dict(VELO_LT_STRING);
    TEST_ASSERT_TRUE(velo_lang_dict_set(dv, velo_lang_int(1),
                                        velo_lang_string_value(s), NULL));
    assert_str_slot(dv->values[0], s);
    TEST_ASSERT_TRUE(velo_lang_dict_value_at(dv, 0).as.str == s);
    /* The doors keep NULL as 0 (a str slot never holds None -- the stamp
     * does not admit it -- but an unwritten pointer slot loads None). */
    TEST_ASSERT_NULL(velo_lang_string_body(NULL));
    TEST_ASSERT_NULL(velo_lang_string_of_body(NULL));
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_NONE,
        VELO_LANG_CELL_TAG_READ(velo_lang_cell_of_slot(0, VELO_LT_STRING)));

    /* A list body (the same value codec). */
    velo_lang_list_pool_t lp = {0};
    struct velo_lang_list *xs = velo_lang_list_new(&lp, 0, VELO_LT_STRING);
    TEST_ASSERT_NOT_NULL(xs);
    TEST_ASSERT_TRUE(velo_lang_list_append(xs, velo_lang_string_value(s)));
    assert_str_slot(xs->body.velo__items[0], s);
    TEST_ASSERT_TRUE(velo_lang_list_get(xs, 0).as.str == s);

    /* The keyed KEY column (velo_lang_keyed_slot/_value), dict and set. */
    struct velo_lang_dict *dk =
        velo_lang_dict_new(&g_dicts, VELO_LT_STRING, VELO_LT_INT);
    TEST_ASSERT_NOT_NULL(dk);
    TEST_ASSERT_TRUE(velo_lang_dict_set(dk, velo_lang_string_value(t),
                                        velo_lang_int(7), NULL));
    assert_str_slot(dk->keys.velo__items[0], t);
    /* read by the column's kind, spelled out (the stamp is STRING) */
    TEST_ASSERT_TRUE(
        velo_lang_keyed_value(dk->keys.velo__items[0], VELO_LT_STRING).as.str ==
        t);

    struct velo_lang_set *st = velo_lang_set_new(&g_sets);
    TEST_ASSERT_NOT_NULL(st);
    st->elem_kind = VELO_LT_STRING;
    TEST_ASSERT_TRUE(velo_lang_set_add(st, velo_lang_string_value(t), NULL));
    assert_str_slot(st->body.velo__items[0], t);
    TEST_ASSERT_TRUE(
        velo_lang_keyed_value(st->body.velo__items[0], VELO_LT_STRING).as.str ==
        t);

    velo_lang_list_pool_free(&lp);
    velo_lang_string_pool_free(&sp);
}

/* A CELL kind (a sum here) stores a pointer to a {tag, obj} cell -- for a
 * None value too, exactly as native's velo_cgproto cell. A replacing store
 * mints a FRESH cell and leaves the old one as it was (cells are immutable, so
 * a value already loaded can never see a later write), and a copy's append
 * mints the copy's own cell. */
static void
test_dict_sum_values_ride_cells(void)
{
    struct velo_lang_dict *d = valued_dict(VELO_LT_SUM);
    velo_lang_cell_t a = elem_cell(1);
    velo_lang_cell_t b = elem_cell(2);
    TEST_ASSERT_TRUE(velo_lang_dict_set_cell(d, velo_lang_int(1), a, NULL));
    TEST_ASSERT_TRUE(velo_lang_dict_set_cell(d, velo_lang_int(2),
                                             velo_lang_cell_none(), NULL));
    TEST_ASSERT_TRUE(d->values[0] != 0);
    TEST_ASSERT_TRUE(d->values[1] != 0); /* a None value has a cell too */
    const velo_lang_cell_t *cell0 =
        (const velo_lang_cell_t *)(uintptr_t)d->values[0];
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(*cell0));
    TEST_ASSERT_TRUE(cell0->as.strct == a.as.strct);
    velo_lang_cell_t none = velo_lang_dict_value_cell_at(d, 1);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(none));

    TEST_ASSERT_TRUE(velo_lang_dict_set_cell(d, velo_lang_int(1), b, NULL));
    TEST_ASSERT_TRUE(d->values[0] != (int64_t)(uintptr_t)cell0);
    TEST_ASSERT_TRUE(cell0->as.strct == a.as.strct); /* the old cell intact */
    TEST_ASSERT_TRUE(velo_lang_dict_value_cell_at(d, 0).as.strct == b.as.strct);

    struct velo_lang_dict *c = valued_dict(VELO_LT_SUM);
    for (size_t i = 0; i < velo_lang_dict_count(d); i++) {
        TEST_ASSERT_TRUE(velo_lang_dict_append_hashed_cell(
            c, velo_lang_dict_key_at(d, i), velo_lang_dict_value_cell_at(d, i),
            velo_lang_dict_hash_at(d, i)));
        TEST_ASSERT_TRUE(c->values[i] != d->values[i]);
    }
    TEST_ASSERT_TRUE(velo_lang_dict_value_cell_at(c, 0).as.strct == b.as.strct);
    TEST_ASSERT_EQUAL_INT(
        VELO_LANG_NONE,
        VELO_LANG_CELL_TAG_READ(velo_lang_dict_value_cell_at(c, 1)));
}

/* THE CELL CENSUS (DEC-412-S2b-1 (a)): exactly the kinds whose runtime tag the
 * static type does not fix ride a cell -- a sum, a protocol, an error union,
 * a `T | None` (its tag says present or absent), and the ANY /
 * unresolved-VAR fallbacks. Every other kind is its bare slot.
 * A new type kind lands in the cell arm by default (always correct); moving it
 * to a bare arm is a deliberate edit of this list. */
static void
test_dict_value_cell_census(void)
{
    for (int k = 0; k < VELO_LT_KIND_COUNT; k++) {
        velo_lang_type_kind_t kind = (velo_lang_type_kind_t)k;
        bool want = kind == VELO_LT_SUM || kind == VELO_LT_PROTOCOL ||
                    kind == VELO_LT_ERRUNION || kind == VELO_LT_OPTIONAL ||
                    kind == VELO_LT_ANY || kind == VELO_LT_VAR;
        TEST_ASSERT_EQUAL_INT_MESSAGE(want, velo_lang_slot_is_cell(kind),
                                      "a value kind's cell/bare arm moved");
    }
}

/* Slot 0 -- an unwritten slot -- loads as None for every POINTER kind and
 * every CELL kind (the cell arm NULL-checks, as native's NULL cgproto), and as
 * its zero value for a scalar kind (gitea #412 S3c-1, §12.3). A dict never
 * exposes an unwritten slot; a list's pre-sized body will (S3c-2). */
static void
test_slot_zero_loads_none(void)
{
    static const velo_lang_type_kind_t none_kinds[] = {
        VELO_LT_SUM,  VELO_LT_PROTOCOL, VELO_LT_ERRUNION, VELO_LT_ANY,
        VELO_LT_VAR,  VELO_LT_STRUCT,   VELO_LT_STRING,   VELO_LT_BYTES,
        VELO_LT_LIST, VELO_LT_TUPLE,    VELO_LT_DICT,     VELO_LT_SET,
        VELO_LT_CHAN, VELO_LT_RANGE,    VELO_LT_FILE,     VELO_LT_SOCKET,
        VELO_LT_FUNC, VELO_LT_ARRAY,    VELO_LT_FUTURE,   VELO_LT_NONE};
    for (size_t k = 0; k < sizeof none_kinds / sizeof none_kinds[0]; k++) {
        char msg[64];
        snprintf(msg, sizeof msg, "slot 0 of kind %d is not None",
                 (int)none_kinds[k]);
        TEST_ASSERT_TRUE_MESSAGE(VELO_LANG_CELL_TAG_READ(velo_lang_cell_of_slot(
                                     0, none_kinds[k])) == VELO_LANG_NONE,
                                 msg);
    }
    velo_lang_cell_t i = velo_lang_cell_of_slot(0, VELO_LT_INT);
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(i) == VELO_LANG_INT);
    TEST_ASSERT_EQUAL_INT64(0, i.as.i);
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(velo_lang_cell_of_slot(
                         0, VELO_LT_BOOL)) == VELO_LANG_BOOL);
    velo_lang_cell_t f = velo_lang_cell_of_slot(0, VELO_LT_FLOAT);
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(f) == VELO_LANG_FLOAT);
    TEST_ASSERT_TRUE(f.as.f == 0.0);
}

/* gitea #412 S3c-2: a VM list's body IS native's velo_list_i64 -- each
 * element one 8-byte slot by the shared codec (an int its value, a float its
 * IEEE bits, a bool 0/1), no keyed column, no cells arena for a bare kind,
 * grown by velo_cglist_next_cap. */
static void
test_list_body_is_native_slots(void)
{
    velo_lang_list_pool_t lp = {0};
    struct velo_lang_list *xs = velo_lang_list_new(&lp, 0, VELO_LT_INT);
    TEST_ASSERT_NOT_NULL(xs);
    TEST_ASSERT_TRUE(velo_lang_list_append(xs, velo_lang_int(-5)));
    TEST_ASSERT_TRUE(velo_lang_list_append(xs, velo_lang_int(INT64_MAX)));
    TEST_ASSERT_EQUAL_INT64(2, xs->body.velo__len);
    TEST_ASSERT_EQUAL_INT64(velo_cglist_next_cap(0), xs->body.velo__cap);
    TEST_ASSERT_EQUAL_INT64(-5, xs->body.velo__items[0]);
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, xs->body.velo__items[1]);
    TEST_ASSERT_NULL(xs->body.velo__hashes);
    TEST_ASSERT_NULL(xs->body.velo__index);
    TEST_ASSERT_NULL(xs->cells);

    const double vals[] = {-0.0, HUGE_VAL, HUGE_VAL - HUGE_VAL, 2.5};
    struct velo_lang_list *fs = velo_lang_list_new(&lp, 0, VELO_LT_FLOAT);
    TEST_ASSERT_NOT_NULL(fs);
    for (size_t i = 0; i < 4; i++) {
        TEST_ASSERT_TRUE(velo_lang_list_append(fs, velo_lang_float(vals[i])));
        /* Reinterpreted, never converted: -0.0 and NaN keep their bits. */
        TEST_ASSERT_EQUAL_INT64(velo_cg_f64_to_slot(vals[i]),
                                fs->body.velo__items[i]);
    }
    velo_lang_cell_t z = velo_lang_list_get_cell(fs, 0);
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(z) == VELO_LANG_FLOAT);
    TEST_ASSERT_EQUAL_INT64(velo_cg_f64_to_slot(-0.0),
                            velo_cg_f64_to_slot(z.as.f)); /* the sign kept */
    TEST_ASSERT_TRUE(velo_lang_list_get(fs, 3).as.f == 2.5);

    struct velo_lang_list *bs = velo_lang_list_new(&lp, 2, VELO_LT_BOOL);
    TEST_ASSERT_NOT_NULL(bs);
    velo_lang_list_set(bs, 1, velo_lang_bool(true));
    TEST_ASSERT_EQUAL_INT64(1, bs->body.velo__items[1]);
    velo_lang_cell_t b = velo_lang_list_get_cell(bs, 1);
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(b) == VELO_LANG_BOOL && b.as.b);

    velo_lang_value_t popped;
    TEST_ASSERT_TRUE(velo_lang_list_pop(xs, &popped));
    TEST_ASSERT_EQUAL_INT64(INT64_MAX, popped.as.i);
    TEST_ASSERT_EQUAL_size_t(1, velo_lang_list_len(xs));
    velo_lang_list_pool_free(&lp);
}

/* DEC-412-S3c-1 (ruled 2026-10-14): an UNWRITTEN slot of a pre-sized list
 * loads as its kind's zero -- 0 / 0.0 / False for a scalar kind (it read
 * None before the flip), None for a pointer or cell kind. No producer
 * exposes one to a program (each fills every slot before the list is
 * reachable; docs/vm-native-layouts-design.md §16), so this is the pin. */
static void
test_list_presized_unwritten_slots_load_zero(void)
{
    velo_lang_list_pool_t lp = {0};
    struct {
        velo_lang_type_kind_t kind;
        velo_lang_value_kind_t tag;
    } const rows[] = {
        {VELO_LT_INT, VELO_LANG_INT},       {VELO_LT_ENUM, VELO_LANG_INT},
        {VELO_LT_CHAR, VELO_LANG_INT},      {VELO_LT_BOOL, VELO_LANG_BOOL},
        {VELO_LT_FLOAT, VELO_LANG_FLOAT},   {VELO_LT_STRING, VELO_LANG_NONE},
        {VELO_LT_STRUCT, VELO_LANG_NONE},   {VELO_LT_LIST, VELO_LANG_NONE},
        {VELO_LT_SUM, VELO_LANG_NONE},      {VELO_LT_ANY, VELO_LANG_NONE},
        {VELO_LT_PROTOCOL, VELO_LANG_NONE},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        struct velo_lang_list *l = velo_lang_list_new(&lp, 3, rows[r].kind);
        TEST_ASSERT_NOT_NULL(l);
        velo_lang_cell_t v = velo_lang_list_get_cell(l, 2);
        char msg[64];
        snprintf(msg, sizeof msg, "unwritten slot of kind %d",
                 (int)rows[r].kind);
        TEST_ASSERT_TRUE_MESSAGE(VELO_LANG_CELL_TAG_READ(v) == rows[r].tag,
                                 msg);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(0, v.as.i, msg); /* 0, 0.0, False */
    }
    velo_lang_list_pool_free(&lp);
}

/* §12.3: a cell-kinded list owns one DISTINCT cell per slot, minted at
 * construction or append; a replacing store overwrites it IN PLACE (the
 * cells arena does not grow, however many stores), a pop leaves a dead cell
 * the next append reuses, and a copy (velo_lang_list_new_like +
 * velo_lang_list_copy_into: slice, deepcopy, CoW) owns FRESH cells, so a
 * later store into the source never reaches it. */
static void
test_list_cell_replaced_in_place(void)
{
    velo_lang_list_pool_t lp = {0};
    struct velo_lang_list *l = velo_lang_list_new(&lp, 2, VELO_LT_SUM);
    TEST_ASSERT_NOT_NULL(l);
    TEST_ASSERT_NOT_NULL(l->cells);
    int64_t c0 = l->body.velo__items[0];
    int64_t c1 = l->body.velo__items[1];
    TEST_ASSERT_TRUE(c0 != 0 && c1 != 0 && c0 != c1);
    size_t used = velo_arena_used(l->cells);
    for (int64_t k = 0; k < 1000; k++) {
        velo_lang_list_set_cell(l, (size_t)(k % 2), elem_cell(k));
    }
    TEST_ASSERT_EQUAL_INT64(c0, l->body.velo__items[0]);
    TEST_ASSERT_EQUAL_INT64(c1, l->body.velo__items[1]);
    TEST_ASSERT_EQUAL_size_t(used, velo_arena_used(l->cells));
    TEST_ASSERT_EQUAL_INT64(999, velo_lang_struct_get_cell(
                                     velo_lang_list_get_cell(l, 1).as.strct, 0)
                                     .as.i);
    velo_lang_list_set_cell(l, 0, velo_lang_cell_none());
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(velo_lang_list_get_cell(l, 0)) ==
                     VELO_LANG_NONE);

    velo_lang_cell_t popped;
    TEST_ASSERT_TRUE(velo_lang_list_pop_cell(l, &popped));
    TEST_ASSERT_EQUAL_INT64(999,
                            velo_lang_struct_get_cell(popped.as.strct, 0).as.i);
    TEST_ASSERT_TRUE(velo_lang_list_append_cell(l, elem_cell(5)));
    TEST_ASSERT_EQUAL_INT64(c1, l->body.velo__items[1]); /* reused */
    TEST_ASSERT_EQUAL_size_t(used, velo_arena_used(l->cells));
    TEST_ASSERT_TRUE(velo_lang_list_append_cell(l, elem_cell(6))); /* new */
    TEST_ASSERT_TRUE(l->body.velo__items[2] != 0);
    TEST_ASSERT_TRUE(velo_arena_used(l->cells) > used);

    struct velo_lang_list *cp = velo_lang_list_new_like(&lp, 3, l);
    TEST_ASSERT_NOT_NULL(cp);
    velo_lang_list_copy_into(cp, l, 0, 3, 1);
    for (size_t i = 0; i < 3; i++) {
        TEST_ASSERT_TRUE(cp->body.velo__items[i] != l->body.velo__items[i]);
    }
    velo_lang_list_set_cell(l, 1, elem_cell(77));
    TEST_ASSERT_EQUAL_INT64(
        5, velo_lang_struct_get_cell(velo_lang_list_get_cell(cp, 1).as.strct, 0)
               .as.i);
    velo_lang_list_pool_free(&lp);
}

/* §14 "For S3c": a load reads the RUNTIME descriptor -- a heterogeneous
 * tuple's per-position kind (velo_lang_list_slot_kind), never a uniform
 * stamp or the reader's static type. */
static void
test_list_loads_by_runtime_descriptor(void)
{
    static const velo_lang_type_kind_t kinds[] = {VELO_LT_FLOAT, VELO_LT_SUM,
                                                  VELO_LT_INT};
    velo_lang_list_pool_t lp = {0};
    struct velo_lang_list *t = velo_lang_tuple_new(&lp, 3, kinds);
    TEST_ASSERT_NOT_NULL(t);
    velo_lang_list_set(t, 0, velo_lang_float(2.5));
    velo_lang_list_set_cell(t, 1, elem_cell(3));
    velo_lang_list_set(t, 2, velo_lang_int(4));
    /* Only the SUM position rides a cell. */
    TEST_ASSERT_EQUAL_INT64(velo_cg_f64_to_slot(2.5), t->body.velo__items[0]);
    TEST_ASSERT_EQUAL_INT64(4, t->body.velo__items[2]);
    TEST_ASSERT_EQUAL_size_t(sizeof(velo_lang_cell_t),
                             velo_arena_used(t->cells));
    velo_lang_cell_t f = velo_lang_list_get_cell(t, 0);
    TEST_ASSERT_TRUE(VELO_LANG_CELL_TAG_READ(f) == VELO_LANG_FLOAT);
    TEST_ASSERT_TRUE(f.as.f == 2.5);
    TEST_ASSERT_EQUAL_INT64(
        3, velo_lang_struct_get_cell(velo_lang_list_get_cell(t, 1).as.strct, 0)
               .as.i);
    TEST_ASSERT_EQUAL_INT64(4, velo_lang_list_get(t, 2).as.i);
    velo_lang_list_pool_free(&lp);
}

/* gitea #72 S5: the codec's WIDEN (velo_lang_cell_of) takes its tag from
 * the STATIC kind, never the value: an enum / char is INT-tagged, bytes is
 * STRING, a NULL pointer of any pointer kind is the None cell, and a bool's
 * payload is rebuilt with its other bytes zero. */
static void
test_cell_of_tags_by_kind(void)
{
    velo_lang_cell_t c = velo_lang_cell_of(VELO_LT_ENUM, velo_lang_int(5));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, VELO_LANG_CELL_TAG_READ(c));
    TEST_ASSERT_EQUAL_INT64(5, c.as.i);
    velo_lang_value_t b = velo_lang_int(-1); /* every byte set */
    b.as.b = true;                           /* then the bool byte */
    c = velo_lang_cell_of(VELO_LT_BOOL, b);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_BOOL, VELO_LANG_CELL_TAG_READ(c));
    TEST_ASSERT_EQUAL_INT64(1, c.as.i);
    c = velo_lang_cell_of(VELO_LT_STRUCT, velo_lang_struct_value(NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(c));
    c = velo_lang_cell_of(VELO_LT_STRING, velo_lang_string_value(NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_NONE, VELO_LANG_CELL_TAG_READ(c));
    velo_lang_value_t e = elem(9);
    c = velo_lang_cell_of(VELO_LT_STRUCT, e);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(c));
    TEST_ASSERT_TRUE(c.as.strct == e.as.strct);
}

/* ...and its NARROW (velo_lang_cell_narrow_slot) reads the payload by the
 * TARGET kind: the int-like pair crosses either way (a bool-tagged cell
 * into an int slot is 0/1, an int-tagged 0/1 into a bool slot), a str is
 * its body, a struct its pointer. */
static void
test_cell_narrow_reads_by_target(void)
{
    velo_lang_cell_t bt =
        velo_lang_cell_make(VELO_LANG_BOOL, velo_lang_bool(true));
    TEST_ASSERT_EQUAL_INT64(1, velo_lang_cell_narrow_slot(bt, VELO_LT_INT));
    TEST_ASSERT_EQUAL_INT64(1, velo_lang_cell_narrow_slot(bt, VELO_LT_BOOL));
    velo_lang_cell_t one = velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(1));
    TEST_ASSERT_EQUAL_INT64(1, velo_lang_cell_narrow_slot(one, VELO_LT_BOOL));
    velo_lang_string_pool_t sp = {0};
    struct velo_lang_string *s = velo_lang_string_new(&sp, "ab", 2);
    TEST_ASSERT_NOT_NULL(s);
    velo_lang_cell_t sc =
        velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(s));
    TEST_ASSERT_EQUAL_INT64((int64_t)(uintptr_t)velo_lang_string_body(s),
                            velo_lang_cell_narrow_slot(sc, VELO_LT_STRING));
    velo_lang_value_t e = elem(4);
    velo_lang_cell_t ec = velo_lang_cell_make(VELO_LANG_STRUCT, e);
    TEST_ASSERT_EQUAL_INT64((int64_t)(uintptr_t)e.as.strct,
                            velo_lang_cell_narrow_slot(ec, VELO_LT_STRUCT));
    velo_lang_string_pool_free(&sp);
}

/* A cell stored into a BARE slot narrows by that slot's kind, and reads
 * back widened by it: velo_lang_cell_store_as / _load_as, and the list's
 * and struct's _cell halves over a bare stamp. */
static void
test_cell_into_bare_slot_narrows(void)
{
    int64_t at[2] = {0, 0};
    velo_lang_cell_store_as(
        at, VELO_LT_INT, velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(42)));
    TEST_ASSERT_EQUAL_INT64(42, at[0]);
    TEST_ASSERT_EQUAL_INT64(0, at[1]); /* one slot, the pair untouched */
    velo_lang_cell_t back = velo_lang_cell_load_as(at, VELO_LT_INT);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, VELO_LANG_CELL_TAG_READ(back));
    TEST_ASSERT_EQUAL_INT64(42, back.as.i);
    velo_lang_cell_t e = elem_cell(6);
    velo_lang_cell_store_as(at, VELO_LT_SUM, e);
    back = velo_lang_cell_load_as(at, VELO_LT_SUM);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(back));
    TEST_ASSERT_TRUE(back.as.strct == e.as.strct);

    velo_lang_list_pool_t lp = {0};
    struct velo_lang_list *xs = velo_lang_list_new(&lp, 1, VELO_LT_FLOAT);
    TEST_ASSERT_NOT_NULL(xs);
    velo_lang_list_set_cell(
        xs, 0, velo_lang_cell_make(VELO_LANG_FLOAT, velo_lang_float(2.5)));
    TEST_ASSERT_EQUAL_INT64(velo_cg_f64_to_slot(2.5), xs->body.velo__items[0]);
    TEST_ASSERT_NULL(xs->cells); /* a bare stamp mints no cell */
    struct velo_lang_struct *st = velo_lang_struct_new(
        &g_structs, velo_lang_struct_layouts_cells(&g_layouts, 1));
    TEST_ASSERT_NOT_NULL(st);
    velo_lang_struct_set_cell(st, 0, e);
    TEST_ASSERT_TRUE(velo_lang_struct_get_cell(st, 0).as.strct == e.as.strct);
    velo_lang_list_pool_free(&lp);
}

/* DEC-72-S5-1: a cell-kinded native argument's VIEW is a borrowed pointer to
 * its cell; velo_lang_native_arg_payload drops the tag, _arg_cell copies the
 * cell (and widens a bare argument by its kind). */
static void
test_native_arg_cell_views(void)
{
    /* The bare argument is a struct (a real pointer), so the payload of
     * either arm is a live address. */
    const velo_lang_type_kind_t kinds[2] = {VELO_LT_SUM, VELO_LT_STRUCT};
    velo_lang_native_ctx_t ctx = {.arg_kinds = kinds};
    velo_lang_cell_t c = elem_cell(3);
    velo_lang_value_t e = elem(7);
    velo_lang_value_t args[2] = {velo_lang_cell_view(&c), e};
    TEST_ASSERT_TRUE(velo_lang_native_arg_payload(&ctx, args, 0).as.strct ==
                     c.as.strct);
    TEST_ASSERT_TRUE(velo_lang_native_arg_payload(&ctx, args, 1).as.strct ==
                     e.as.strct);
    velo_lang_cell_t a0 = velo_lang_native_arg_cell(&ctx, args, 0);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(a0));
    TEST_ASSERT_TRUE(a0.as.strct == c.as.strct);
    velo_lang_cell_t a1 = velo_lang_native_arg_cell(&ctx, args, 1);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_STRUCT, VELO_LANG_CELL_TAG_READ(a1));
    TEST_ASSERT_TRUE(a1.as.strct == e.as.strct);
    /* (A context without kinds -- the checker-less tier's ANY answer -- is
     * gone: every call site bakes its kinds, gitea #753.) */
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_growth_hashes_once_per_add);
    RUN_TEST(test_set_distinct_hashes_sharing_a_chain_never_compare);
    RUN_TEST(test_set_collisions_compare_in_insertion_order);
    RUN_TEST(test_set_collision_order_survives_resize_and_rebuild);
    RUN_TEST(test_set_collision_order_survives_a_remove_on_either_side);
    RUN_TEST(test_dict_collision_order_survives_resize);
    RUN_TEST(test_set_remove_runs_no_further_dunder);
    RUN_TEST(test_set_copy_carries_hashes);
    RUN_TEST(test_dict_growth_update_and_copy_counts);
    RUN_TEST(test_vm_int_key_rules_are_the_shared_ones);
    RUN_TEST(test_vm_str_key_rules_are_the_shared_ones);
    RUN_TEST(test_dict_float_values_are_their_bits);
    RUN_TEST(test_dict_bare_values_are_their_payload);
    RUN_TEST(test_dict_sum_values_ride_cells);
    RUN_TEST(test_dict_value_cell_census);
    RUN_TEST(test_slot_zero_loads_none);
    RUN_TEST(test_list_body_is_native_slots);
    RUN_TEST(test_str_slots_hold_the_native_body);
    RUN_TEST(test_list_presized_unwritten_slots_load_zero);
    RUN_TEST(test_list_cell_replaced_in_place);
    RUN_TEST(test_list_loads_by_runtime_descriptor);
    RUN_TEST(test_cell_of_tags_by_kind);
    RUN_TEST(test_cell_narrow_reads_by_target);
    RUN_TEST(test_cell_into_bare_slot_narrows);
    RUN_TEST(test_native_arg_cell_views);
    return UNITY_END();
}
