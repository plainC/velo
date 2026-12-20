/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_keyed_counts_native.c
 * @brief test_lang_keyed_counts' NATIVE twin (gitea #412 S1, DEC-412-10): the
 *        dunder COUNT rule (gitea #391) against the entry points the emitted
 *        C calls -- cgobj.h's velo_cgkeyed_set_* / velo_cgkeyed_dict_* over
 *        the shared probe in velo/lang/cgkeyed.h, and the crossing copy's
 *        velo_cglist_i64_append_hashed.
 *
 * WHY THIS EXISTS: since #412 the VM and the C backend run ONE probe, so a
 * bug inside it (comparing every element, an index rebuild that reorders a
 * collision chain) makes both backends print the SAME wrong trace and every
 * codegen-PARITY case still passes -- parity cannot see a shared bug by
 * construction. These absolute counts (and test_lang_keyed_counts' VM twin)
 * are the probe's teeth; before #412 native's keyed probe was pinned only end
 * to end. The assertions are the VM twin's, line for line: `__hash__` EXACTLY
 * ONCE per add / lookup / remove, on the query; `__eq__` only against a stored
 * element whose cached hash is EQUAL, in insertion order, first match, as
 * `eq(stored, query)`; growth, a remove's index rebuild and a copy run
 * neither. An element here is its own slot value (an int standing in for a
 * struct pointer), so the callbacks read it directly.
 */

#include <stdatomic.h> /* velo_hash_keyed_seen */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf (the str keys) */
#include <string.h> /* strlen */

#include "velo/arena.h"
#include "velo/core/thread.h" /* the cross-thread re-key */
#include "velo/hashkey.h" /* the CONTAINER level: a placement key per index */
#include "velo/lang/cgkeyed.h"
#include "velo/lang/cgkeyed_bulk.h"
#include "velo/lang/cgll.h"
#include "velo/lang/cgobj.h"
#include "velo/lang/int_ops.h" /* velo_lang_hash_bytes (the str-key hash) */
#include "velo/types.h"

#include "unity.h"

static velo_arena_t g_arena;
static velo_error_code_t g_err;

/* The counting callbacks: hash(x) = x / g_hash_div (a divisor of 1 gives each
 * element its own hash, a huge one collides them all); each eq call records
 * its (stored, query) pair so the argument ORDER is checked too. */
static int g_hashes;
static int g_eqs;
static int64_t g_hash_div;
static int64_t g_eq_self[64];
static int64_t g_eq_other[64];

static bool
count_hash(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    g_hashes++;
    *out = slot / g_hash_div;
    return true;
}

static bool
count_eq(void *ctx, int64_t stored, int64_t query, bool *out)
{
    (void)ctx;
    if (g_eqs < 64) {
        g_eq_self[g_eqs] = stored;
        g_eq_other[g_eqs] = query;
    }
    g_eqs++;
    *out = stored == query;
    return true;
}

static const velo_cgkeyed_ops g_ops = {count_hash, count_eq, NULL};

void
setUp(void)
{
    velo_arena_init(&g_arena, 0);
    g_err = VELO_SUCCESS;
    g_hashes = 0;
    g_eqs = 0;
    g_hash_div = 1;
}

void
tearDown(void)
{
    velo_arena_fini(&g_arena);
}

static velo_list_i64 *
new_set(void)
{
    velo_list_i64 *s = velo_cglist_i64_new(&g_arena, (const int64_t *)0, 0);
    TEST_ASSERT_TRUE(s != &velo_cg_oom_list);
    return s;
}

static velo_cgdict_ii *
new_dict(void)
{
    velo_cgdict_ii *d =
        velo_cgdict_ii_new(&g_arena, (const int64_t *)0, (const int64_t *)0, 0);
    TEST_ASSERT_TRUE(d != &velo_cg_oom_dict_ii);
    return d;
}

static void
add(velo_list_i64 *s, int64_t x)
{
    velo_cgkeyed_set_add(&g_arena, s, x, &g_ops, &g_err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
}

static bool
contains(velo_list_i64 *s, int64_t x)
{
    bool r = velo_cgkeyed_set_contains(s, x, &g_ops, &g_err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    return r;
}

/* 100 distinct adds cross the index's 8 -> 16 -> ... -> 256 resizes; every
 * resize re-places the entries from their CACHED hashes, so the count is the
 * number of adds. */
static void
test_set_growth_hashes_once_per_add(void)
{
    velo_list_i64 *s = new_set();
    for (int64_t i = 0; i < 100; i++) {
        add(s, i);
        TEST_ASSERT_EQUAL_INT((int)i + 1, g_hashes);
    }
    TEST_ASSERT_EQUAL_INT(0, g_eqs); /* distinct hashes: never compared */
    TEST_ASSERT_EQUAL_INT64(100, s->velo__len);
}

/* DISTINCT hashes that share a probe CHAIN never compare: 0, 8 and 16 all
 * home to slot 0 of the 8-slot index, so a probe for 16 walks past 0 and 8
 * -- and must skip both on the cached hash alone. The case the count rule's
 * "only an EQUAL cached hash" exists for; every-element comparison passes
 * every collision test above and fails only this. */
static void
test_set_distinct_hashes_sharing_a_chain_never_compare(void)
{
    velo_list_i64 *s = new_set();
    const int64_t x[3] = {0, 8, 16};
    for (int k = 0; k < 3; k++) {
        add(s, x[k]);
    }
    TEST_ASSERT_EQUAL_INT(3, g_hashes);
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    TEST_ASSERT_TRUE(contains(s, 16));
    TEST_ASSERT_EQUAL_INT(4, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs); /* only 16 itself */
    TEST_ASSERT_EQUAL_INT64(16, g_eq_self[0]);
}

/* All-colliding elements: the n-th add compares against the n-1 stored ones,
 * in insertion order, stored first. */
static void
test_set_collisions_compare_in_insertion_order(void)
{
    g_hash_div = 1000; /* every x below 1000 hashes to 0 */
    velo_list_i64 *s = new_set();
    for (int64_t i = 0; i < 6; i++) {
        add(s, i);
    }
    TEST_ASSERT_EQUAL_INT(6, g_hashes);
    TEST_ASSERT_EQUAL_INT(0 + 1 + 2 + 3 + 4 + 5, g_eqs);
    /* The 6th add (query 5): records 10..14 -- (0,5) (1,5) (2,5) (3,5) (4,5).
     */
    for (int k = 0; k < 5; k++) {
        TEST_ASSERT_EQUAL_INT64(k, g_eq_self[10 + k]);
        TEST_ASSERT_EQUAL_INT64(5, g_eq_other[10 + k]);
    }
    g_hashes = 0;
    g_eqs = 0;
    TEST_ASSERT_TRUE(contains(s, 3));
    TEST_ASSERT_EQUAL_INT(1, g_hashes);
    TEST_ASSERT_EQUAL_INT(4, g_eqs); /* 0, 1, 2 miss; 3 matches and stops */
}

/* The order survives the index GROWTH (12 colliding adds cross 8 -> 16) and a
 * remove's rebuild (the survivors, still in order). */
static void
test_set_collision_order_survives_resize_and_rebuild(void)
{
    g_hash_div = 1000;
    velo_list_i64 *s = new_set();
    for (int64_t i = 0; i < 12; i++) {
        add(s, i);
    }
    g_eqs = 0;
    TEST_ASSERT_FALSE(contains(s, 500));
    TEST_ASSERT_EQUAL_INT(12, g_eqs);
    for (int k = 0; k < 12; k++) {
        TEST_ASSERT_EQUAL_INT64(k, g_eq_self[k]);
    }
    TEST_ASSERT_TRUE(velo_cgkeyed_set_remove(s, 4, &g_ops, &g_err));
    g_eqs = 0;
    TEST_ASSERT_FALSE(contains(s, 500));
    TEST_ASSERT_EQUAL_INT(11, g_eqs);
    for (int k = 0; k < 11; k++) {
        TEST_ASSERT_EQUAL_INT64(k < 4 ? k : k + 1, g_eq_self[k]);
    }
}

/* The dict twin of the resize-order pin. */
static void
test_dict_collision_order_survives_resize(void)
{
    g_hash_div = 1000;
    velo_cgdict_ii *d = new_dict();
    for (int64_t i = 0; i < 12; i++) {
        velo_cgkeyed_dict_set(&g_arena, d, i, i, &g_ops, &g_err);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    g_eqs = 0;
    TEST_ASSERT_TRUE(velo_cgkeyed_dict_find(d, 500, &g_ops, &g_err) < 0);
    TEST_ASSERT_EQUAL_INT(12, g_eqs);
    for (int k = 0; k < 12; k++) {
        TEST_ASSERT_EQUAL_INT64(k, g_eq_self[k]);
    }
}

/* remove hashes the query once; re-storing the moved side's index entries
 * reads their cached hashes and calls nothing. A remove MISS latches the
 * VM's fault kind. */
static void
test_set_remove_runs_no_further_dunder(void)
{
    velo_list_i64 *s = new_set();
    for (int64_t i = 0; i < 20; i++) {
        add(s, i);
    }
    g_hashes = 0;
    g_eqs = 0;
    TEST_ASSERT_TRUE(velo_cgkeyed_set_remove(s, 7, &g_ops, &g_err));
    TEST_ASSERT_EQUAL_INT(1, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
    TEST_ASSERT_EQUAL_INT64(19, s->velo__len);
    /* the rebuilt index still finds a survivor, with one hash + one eq */
    TEST_ASSERT_TRUE(contains(s, 19));
    TEST_ASSERT_EQUAL_INT(2, g_hashes);
    TEST_ASSERT_EQUAL_INT(2, g_eqs);
    TEST_ASSERT_FALSE(velo_cgkeyed_set_remove(s, 7, &g_ops, &g_err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, g_err);
}

/* A copy carries each entry's cached hash (velo_cglist_i64_append_hashed, the
 * emitted crossing copy's step) and runs no dunder at all; the copy is then
 * probed by the cached hash it was given. */
static void
test_set_copy_carries_hashes(void)
{
    velo_list_i64 *src = new_set();
    for (int64_t i = 0; i < 40; i++) {
        add(src, i);
    }
    g_hashes = 0;
    g_eqs = 0;
    velo_list_i64 *dst = new_set();
    for (int64_t i = 0; i < src->velo__len; i++) {
        velo_cglist_i64_append_hashed(&g_arena, dst, src->velo__items[i],
                                      src->velo__hashes[i]);
    }
    TEST_ASSERT_EQUAL_INT(0, g_hashes);
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    int64_t at = -1;
    TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OK,
                          velo_cgkeyed_find_h(dst, 33, 33, &g_ops, &at));
    TEST_ASSERT_EQUAL_INT64(33, at);
    TEST_ASSERT_EQUAL_INT(0, g_hashes);
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
}

/* The dict twin: growth, an update of an existing key, and a copy. */
static void
test_dict_growth_update_and_copy_counts(void)
{
    velo_cgdict_ii *d = new_dict();
    for (int64_t i = 0; i < 100; i++) {
        velo_cgkeyed_dict_set(&g_arena, d, i, i, &g_ops, &g_err);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_EQUAL_INT(100, g_hashes);
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    velo_cgkeyed_dict_set(&g_arena, d, 42, 0, &g_ops, &g_err);
    TEST_ASSERT_EQUAL_INT(101, g_hashes); /* ONE hash serves find + store */
    TEST_ASSERT_EQUAL_INT(1, g_eqs);
    TEST_ASSERT_EQUAL_INT64(42, g_eq_self[0]); /* eq(stored, query) */
    TEST_ASSERT_EQUAL_INT64(100, d->velo__len);
    TEST_ASSERT_EQUAL_INT64(0, d->velo__values[42]); /* updated in place */
    TEST_ASSERT_EQUAL_INT64(
        99, velo_cgkeyed_dict_get(d, 99, &g_ops, &g_err)); /* value kept */
    TEST_ASSERT_EQUAL_INT(102, g_hashes);
    TEST_ASSERT_EQUAL_INT(2, g_eqs);
    velo_list_i64 keys = velo_cgkeyed_dict_view(d);
    velo_list_i64 c = {0};
    for (int64_t i = 0; i < keys.velo__len; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OK,
                              velo_cgkeyed_append_hashed(
                                  &g_arena, &c, keys.velo__items[i],
                                  keys.velo__hashes[i], (velo_cgkeyed_col *)0));
    }
    TEST_ASSERT_EQUAL_INT(102, g_hashes);
    TEST_ASSERT_EQUAL_INT(2, g_eqs);
    int64_t at = -1;
    TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OK,
                          velo_cgkeyed_find_h(&c, 99, 99, &g_ops, &at));
    TEST_ASSERT_EQUAL_INT64(99, at);
    TEST_ASSERT_EQUAL_INT(102, g_hashes);
    TEST_ASSERT_EQUAL_INT(3, g_eqs);
}

/* A faulting callback stops the probe and is reported, never read as a miss
 * the wrapper then appends past (the VM drains the same verdict). */
static bool
fail_eq(void *ctx, int64_t stored, int64_t query, bool *out)
{
    (void)ctx;
    (void)stored;
    (void)query;
    (void)out;
    g_eqs++;
    return false;
}

static void
test_faulting_eq_stops_and_reports(void)
{
    g_hash_div = 1000;
    velo_list_i64 *s = new_set();
    for (int64_t i = 0; i < 3; i++) {
        add(s, i);
    }
    velo_cgkeyed_ops bad = {count_hash, fail_eq, NULL};
    g_eqs = 0;
    int64_t at = 7;
    TEST_ASSERT_EQUAL_INT(
        VELO_CGKEYED_FAULTED,
        velo_cgkeyed_add(&g_arena, s, 9, &bad, (velo_cgkeyed_col *)0, &at));
    TEST_ASSERT_EQUAL_INT(1, g_eqs); /* stopped at the first stored element */
    TEST_ASSERT_EQUAL_INT64(3, s->velo__len); /* nothing appended */
    TEST_ASSERT_EQUAL_INT(
        VELO_CGKEYED_FAULTED,
        velo_cgkeyed_remove(s, 1, NULL, (velo_cgkeyed_col *)0));
}

/* The optional parallel COLUMN (a dict's values) grows with the body and a
 * remove compacts it in step, so position i's value stays element i's. No
 * dict remove exists in the language yet, so this is the only pin of the
 * column-compaction branch. (The "an OOM leaves the body and column
 * untouched" claim is pinned by inspection only: every allocation precedes
 * the first write -- there is no failing-arena seam to plant one.) */
static void
test_column_stays_parallel_across_growth_and_remove(void)
{
    velo_list_i64 k = {0};
    velo_cgkeyed_col col = {NULL, sizeof(int64_t)};
    for (int64_t i = 0; i < 20; i++) {
        int64_t at = -1;
        TEST_ASSERT_EQUAL_INT(
            VELO_CGKEYED_OK,
            velo_cgkeyed_add(&g_arena, &k, i, &g_ops, &col, &at));
        TEST_ASSERT_EQUAL_INT64(i, at);
        int64_t *vals = (int64_t *)col.velo__base;
        TEST_ASSERT_NOT_NULL(vals);
        if (vals != NULL) { /* spelled for the analyzer; asserted above */
            vals[at] = i * 10;
        }
    }
    TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OK,
                          velo_cgkeyed_remove(&k, 3, &g_ops, &col));
    TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OK,
                          velo_cgkeyed_remove(&k, 0, &g_ops, &col));
    TEST_ASSERT_EQUAL_INT64(18, k.velo__len);
    for (int64_t i = 0; i < k.velo__len; i++) {
        TEST_ASSERT_EQUAL_INT64(k.velo__items[i] * 10,
                                ((int64_t *)col.velo__base)[i]);
    }
    int64_t at = -1;
    TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OK,
                          velo_cgkeyed_find(&k, 19, &g_ops, &at));
    TEST_ASSERT_EQUAL_INT64(190, ((int64_t *)col.velo__base)[at]);
}

/* gitea #412 S2: a native Set[int] (and Set[bool]/Set[enum]/Set[char]) IS a
 * keyed body. The helpers the emitted C calls for it -- velo_cgset_new / _add
 * / _i64_contains / _remove / _eq / _i64_dup -- keep its hash and index
 * columns current under the int-key rules (velo_cgkeyed_int_ops), so a probe
 * is O(1) where it was a linear scan. Pinned ABSOLUTELY (the columns exist and
 * hold each element's int hash; a copy carries them), because a Set[int] that
 * silently fell back to a plain list would still answer `in` correctly only
 * if every probe were a scan -- which is exactly what this slice removed. */
static void
test_int_set_is_a_keyed_body(void)
{
    const int64_t src[] = {5, -3, 5, INT64_MIN, 0, INT64_MAX, -3, 7};
    velo_list_i64 *s = velo_cgset_new(&g_arena, src, 8);
    TEST_ASSERT_EQUAL_INT64(6, s->velo__len); /* duplicates dropped */
    const int64_t order[] = {5, -3, INT64_MIN, 0, INT64_MAX, 7};
    TEST_ASSERT_NOT_NULL(s->velo__hashes);
    TEST_ASSERT_NOT_NULL(s->velo__index);
    for (int64_t i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL_INT64(order[i], s->velo__items[i]); /* insertion */
        TEST_ASSERT_EQUAL_INT64(velo_cgkeyed_int_hash(order[i]),
                                s->velo__hashes[i]);
        TEST_ASSERT_TRUE(velo_cgset_i64_contains(s, order[i]));
    }
    TEST_ASSERT_FALSE(velo_cgset_i64_contains(s, 6));
    /* Growth across several index resizes, then removes that rebuild it. */
    for (int64_t i = 100; i < 400; i++) {
        velo_cgset_add(&g_arena, s, i);
    }
    TEST_ASSERT_EQUAL_INT64(306, s->velo__len);
    TEST_ASSERT_TRUE(s->velo__index_cap >= 512); /* <= 3/4 full */
    velo_cgset_remove(s, 250, &g_err);
    velo_cgset_remove(s, INT64_MIN, &g_err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_FALSE(velo_cgset_i64_contains(s, 250));
    TEST_ASSERT_FALSE(velo_cgset_i64_contains(s, INT64_MIN));
    TEST_ASSERT_TRUE(velo_cgset_i64_contains(s, 399));
    TEST_ASSERT_TRUE(velo_cgset_i64_contains(s, 0));
    TEST_ASSERT_EQUAL_INT64(304, s->velo__len);
    velo_cgset_remove(s, 250, &g_err); /* a miss faults (set.remove) */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, g_err);
    g_err = VELO_SUCCESS;
    /* The crossing copy carries the columns: every member found, order kept. */
    velo_list_i64 *c = velo_cgset_i64_dup(&g_arena, s);
    TEST_ASSERT_EQUAL_INT64(s->velo__len, c->velo__len);
    TEST_ASSERT_NOT_NULL(c->velo__index);
    for (int64_t i = 0; i < s->velo__len; i++) {
        TEST_ASSERT_EQUAL_INT64(s->velo__items[i], c->velo__items[i]);
        TEST_ASSERT_TRUE(velo_cgset_i64_contains(c, s->velo__items[i]));
    }
    TEST_ASSERT_FALSE(velo_cgset_i64_contains(c, 250));
    TEST_ASSERT_TRUE(velo_cgset_eq(s, c));
    velo_cgset_add(&g_arena, c, 250);
    TEST_ASSERT_FALSE(velo_cgset_eq(s, c));
    /* A LIST keeps no keyed columns: List[int] membership stays the scan. */
    velo_list_i64 *l = velo_cglist_i64_new(&g_arena, src, 8);
    TEST_ASSERT_NULL(l->velo__hashes);
    TEST_ASSERT_TRUE(velo_cgset_contains(l, INT64_MAX));
}

/* The CONTAINER level gives every index its own placement key: a body and
 * its crossing copy place the same cached hashes under two keys, so the home
 * slot of a hash differs between them, and both still find every member,
 * remove by backward shift and iterate in insertion order. PROCESS and FAST
 * leave an index unkeyed (home = the hash). */
static void
test_container_level_keys_each_index(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    velo_list_i64 *p = velo_cgset_new(&g_arena, (const int64_t *)0, 0);
    velo_cgset_add(&g_arena, p, 1);
    TEST_ASSERT_NOT_NULL(p->velo__index);
    TEST_ASSERT_FALSE(velo_cgkeyed_keyed(p->velo__index));
    TEST_ASSERT_EQUAL_UINT64(
        (uint64_t)p->velo__hashes[0],
        velo_cgkeyed__home(p->velo__index, p->velo__hashes[0]));
    velo_hash_setup(VELO_HASH_CONTAINER, true, 0);
    velo_list_i64 *s = velo_cgset_new(&g_arena, (const int64_t *)0, 0);
    for (int64_t i = 0; i < 300; i++) {
        velo_cgset_add(&g_arena, s, i * 7919);
    }
    velo_list_i64 *c = velo_cgset_i64_dup(&g_arena, s);
    TEST_ASSERT_NOT_NULL(s->velo__index);
    TEST_ASSERT_NOT_NULL(c->velo__index);
    TEST_ASSERT_TRUE(velo_cgkeyed_keyed(s->velo__index));
    TEST_ASSERT_TRUE(velo_cgkeyed_keyed(c->velo__index));
    const int64_t *ks = velo_cgkeyed_pkey(s->velo__index);
    const int64_t *kc = velo_cgkeyed_pkey(c->velo__index);
    TEST_ASSERT_TRUE(ks[0] != kc[0] || ks[1] != kc[1]);
    TEST_ASSERT_EQUAL_INT64(s->velo__index_cap, c->velo__index_cap);
    int moved = 0;
    for (int64_t i = 0; i < 300; i++) {
        TEST_ASSERT_EQUAL_INT64(i * 7919, s->velo__items[i]);
        TEST_ASSERT_EQUAL_INT64(i * 7919, c->velo__items[i]);
        TEST_ASSERT_EQUAL_INT64(s->velo__hashes[i], c->velo__hashes[i]);
        uint64_t m = (uint64_t)s->velo__index_cap - 1;
        moved += (velo_cgkeyed__home(s->velo__index, s->velo__hashes[i]) & m) !=
                 (velo_cgkeyed__home(c->velo__index, c->velo__hashes[i]) & m);
        TEST_ASSERT_TRUE(velo_cgset_i64_contains(s, i * 7919));
        TEST_ASSERT_TRUE(velo_cgset_i64_contains(c, i * 7919));
    }
    TEST_ASSERT_TRUE(moved > 200); /* two independent placements */
    for (int64_t i = 0; i < 300; i += 3) {
        velo_cgset_remove(c, i * 7919, &g_err);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    for (int64_t i = 0; i < 300; i++) {
        TEST_ASSERT_EQUAL(i % 3 != 0, velo_cgset_i64_contains(c, i * 7919));
    }
    velo_hash_state = saved;
}

/* The key costs nothing until it is needed: an index at FAST or PROCESS
 * carries the 3-word header (8 slots: 88 bytes), a keyed one (CONTAINER, or
 * after the probe guard fires) three words more, and its first index is
 * keyed at CONTAINER. */
static void
test_unkeyed_index_pays_no_key_words(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    velo_arena_t a;
    velo_arena_init(&a, 0);
    int64_t *x = velo_cgkeyed__index_alloc(&a, 8, NULL, false);
    TEST_ASSERT_NOT_NULL(x);
    TEST_ASSERT_FALSE(velo_cgkeyed_keyed(x));
    TEST_ASSERT_EQUAL_size_t(88, velo_arena_used(&a));
    velo_arena_fini(&a);
    velo_hash_setup(VELO_HASH_CONTAINER, true, 0);
    velo_arena_init(&a, 0);
    x = velo_cgkeyed__index_alloc(&a, 8, NULL, false);
    TEST_ASSERT_NOT_NULL(x);
    TEST_ASSERT_TRUE(velo_cgkeyed_keyed(x));
    TEST_ASSERT_EQUAL_size_t(88 + 24, velo_arena_used(&a));
    velo_arena_fini(&a);
    velo_list_i64 *s = velo_cgset_new(&g_arena, (const int64_t *)0, 0);
    velo_cgset_add(&g_arena, s, 1);
    TEST_ASSERT_NOT_NULL(s->velo__index);
    TEST_ASSERT_TRUE(velo_cgkeyed_keyed(s->velo__index));
    velo_hash_state = saved;
}

/* Hashes whose low 20 bits are zero: one home slot for every element of an
 * unkeyed index up to 2^20 slots, the shape a flood of chosen keys builds. */
static bool
cluster_hash(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    *out = (int64_t)((uint64_t)slot << 20);
    return true;
}

/* Every element the same hash: a program's constant `__hash__`. */
static bool
constant_hash(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    (void)slot;
    *out = 42;
    return true;
}

/* The longest run any element of @p s sits from its home slot. */
static int64_t
longest_probe(const velo_list_i64 *s)
{
    uint64_t m = (uint64_t)s->velo__index_cap - 1;
    int64_t off = *velo_cgkeyed_off_at(s->velo__index);
    int64_t worst = 0;
    for (uint64_t slot = 0; slot <= m; slot++) {
        int64_t v = s->velo__index[slot];
        if (v != -1) {
            uint64_t home =
                velo_cgkeyed__home(s->velo__index, s->velo__hashes[v - off]) &
                m;
            int64_t d = (int64_t)((slot - home) & m);
            worst = d > worst ? d : worst;
        }
    }
    return worst;
}

/* THE PROBE GUARD at the default level: 4000 distinct hashes sharing one
 * home slot would make each insert walk every earlier one; past
 * the guard's limit (velo_cgkeyed__guard_limit) the body takes a placement key
 * and the run breaks up. No __eq__ runs (no two hashes are equal) and every
 * member stays found, in insertion order. */
static void
test_probe_guard_rekeys_a_clustered_body(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    const velo_cgkeyed_ops ops = {cluster_hash, count_eq, NULL};
    velo_list_i64 *s = new_set();
    for (int64_t i = 1; i <= 4000; i++) {
        velo_cgkeyed_set_add(&g_arena, s, i, &ops, &g_err);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_NOT_NULL(s->velo__index);
    TEST_ASSERT_TRUE(velo_cgkeyed_keyed(s->velo__index));
    TEST_ASSERT_TRUE(longest_probe(s) <=
                     velo_cgkeyed__guard_limit(s->velo__index_cap));
    TEST_ASSERT_EQUAL_INT(0, g_eqs);
    for (int64_t i = 1; i <= 4000; i++) {
        TEST_ASSERT_EQUAL_INT64(i, s->velo__items[i - 1]);
        TEST_ASSERT_TRUE(velo_cgkeyed_set_contains(s, i, &ops, &g_err));
    }
    velo_hash_state = saved;
}

/* Equality with no counting, safe on any thread. */
static bool
plain_eq(void *ctx, int64_t stored, int64_t query, bool *out)
{
    (void)ctx;
    *out = stored == query;
    return true;
}

static const velo_cgkeyed_ops g_cluster_ops = {cluster_hash, plain_eq, NULL};

/* One thread's share of the cross-thread re-key: the body, its own arena,
 * and how many of 1..4000 it found (4001 must miss). */
typedef struct rekey_job {
    velo_arena_t arena;
    velo_list_i64 *s;
    int64_t found;
} rekey_job;

static int64_t
rekey_lookups(velo_list_i64 *s)
{
    int64_t n = 0;
    velo_error_code_t err = VELO_SUCCESS;
    for (int64_t i = 1; i <= 4000; i++) {
        n += velo_cgkeyed_set_contains(s, i, &g_cluster_ops, &err) ? 1 : 0;
    }
    n -= velo_cgkeyed_set_contains(s, 4001, &g_cluster_ops, &err) ? 1 : 0;
    return err == VELO_SUCCESS ? n : -1;
}

/* Build a clustered body (the guard re-keys it here), then look it up. */
static void *
rekey_build(void *arg)
{
    rekey_job *j = (rekey_job *)arg;
    velo_error_code_t err = VELO_SUCCESS;
    j->s = velo_cglist_i64_new(&j->arena, (const int64_t *)0, 0);
    for (int64_t i = 1; i <= 4000; i++) {
        velo_cgkeyed_set_add(&j->arena, j->s, i, &g_cluster_ops, &err);
    }
    j->found = err == VELO_SUCCESS ? rekey_lookups(j->s) : -1;
    return NULL;
}

/* Look a shared, no longer changing body up. */
static void *
rekey_read(void *arg)
{
    rekey_job *j = (rekey_job *)arg;
    j->found = rekey_lookups(j->s);
    return NULL;
}

/* A body the probe guard re-keys on one thread, in a process with no keyed
 * index yet (velo_hash_keyed_seen clear), is found by the thread that built
 * it, then by this thread after the join and by four threads reading it at
 * once: the flag the re-key sets travels with the body. FAST and PROCESS. */
static void
test_probe_guard_rekey_seen_across_threads(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    const bool saved_seen = atomic_load(&velo_hash_keyed_seen);
    const velo_hash_level_t levels[] = {VELO_HASH_FAST, VELO_HASH_PROCESS};
    for (size_t l = 0; l < 2; l++) {
        velo_hash_setup(levels[l], true, 0);
        atomic_store(&velo_hash_keyed_seen, false);
        rekey_job b;
        velo_arena_init(&b.arena, 0);
        velo_thread_t t;
        TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&t, rekey_build, &b));
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&t));
        TEST_ASSERT_EQUAL_INT64(4000, b.found);
        TEST_ASSERT_EQUAL_INT64(4000, rekey_lookups(b.s));
        TEST_ASSERT_TRUE(velo_cgkeyed_keyed(b.s->velo__index));
        TEST_ASSERT_TRUE(atomic_load(&velo_hash_keyed_seen));
        rekey_job r[4];
        velo_thread_t rt[4];
        for (int k = 0; k < 4; k++) {
            r[k].s = b.s;
            TEST_ASSERT_EQUAL_INT(0,
                                  velo_thread_spawn(&rt[k], rekey_read, &r[k]));
        }
        for (int k = 0; k < 4; k++) {
            TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&rt[k]));
            TEST_ASSERT_EQUAL_INT64(4000, r[k].found);
        }
        velo_arena_fini(&b.arena);
    }
    atomic_store(&velo_hash_keyed_seen, saved_seen);
    velo_hash_state = saved;
}

/* A constant hash cannot be broken up by any key: the body still works
 * (every member found, never a fault), and the guard re-keys again only once
 * the body has doubled since its last re-key, so 1000 equal hashes re-key a
 * handful of times, not once per insert. */
static void
test_probe_guard_bounds_a_constant_hash(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    const velo_cgkeyed_ops ops = {constant_hash, count_eq, NULL};
    velo_list_i64 *s = new_set();
    int rekeys = 0;
    int64_t last = 0;
    for (int64_t i = 1; i <= 1000; i++) {
        velo_cgkeyed_set_add(&g_arena, s, i, &ops, &g_err);
        TEST_ASSERT_NOT_NULL(s->velo__index);
        if (velo_cgkeyed_keyed(s->velo__index) &&
            velo_cgkeyed_guard_len(s->velo__index) != last) {
            last = velo_cgkeyed_guard_len(s->velo__index);
            rekeys++;
        }
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_EQUAL_INT64(1000, s->velo__len);
    TEST_ASSERT_TRUE(rekeys >= 1 && rekeys <= 3);
    for (int64_t i = 1; i <= 1000; i++) {
        TEST_ASSERT_TRUE(velo_cgkeyed_set_contains(s, i, &ops, &g_err));
    }
    velo_hash_state = saved;
}

/* Ordinary keys never fire the guard: a million random ints at PROCESS
 * leave the body unkeyed (the limit grows with the capacity, above the
 * runs linear probing builds at 3/4 load). */
static void
test_probe_guard_ignores_random_keys(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    velo_list_i64 *s = velo_cgset_new(&g_arena, (const int64_t *)0, 0);
    uint64_t x = 0x9e3779b97f4a7c15ULL;
    for (int i = 0; i < 1000000; i++) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        velo_cgset_add(&g_arena, s, (int64_t)x);
    }
    TEST_ASSERT_NOT_NULL(s->velo__index);
    TEST_ASSERT_FALSE(velo_cgkeyed_keyed(s->velo__index));
    velo_hash_state = saved;
}

/* The inverse of an xorshift step x ^ (x >> s). */
static uint64_t
unxorshift(uint64_t y, int s)
{
    uint64_t x = y;
    for (int i = 0; i < 64 / s + 1; i++) {
        x = y ^ (x >> s);
    }
    return x;
}

/* The int whose FAST hash (velo_hash_mix64) is @p h: the splitmix64
 * finaliser run backwards (the multipliers' inverses mod 2^64). */
static int64_t
unmix64(uint64_t h)
{
    uint64_t x = unxorshift(h, 31) * 0x319642b2d24d8ec3ULL;
    x = unxorshift(x, 27) * 0x96de1b173f119089ULL;
    return (int64_t)(unxorshift(x, 30) - 0x9e3779b97f4a7c15ULL);
}

/* Chosen keys: 20k ints whose FAST hash has 24 low zero bits, one home slot
 * for all of them. At FAST the probe guard must key the body; at PROCESS the
 * process key alone spreads them (the body stays unkeyed), and at CONTAINER
 * the guard never fires either: each defence is pinned on its own. */
static void
test_chosen_keys_need_the_guard_only_at_fast(void)
{
    const velo_hash_state_t saved = velo_hash_state;
    TEST_ASSERT_EQUAL_INT64(INT64_C(1) << 24,
                            velo_hash_mix64(unmix64(UINT64_C(1) << 24)));
    const velo_hash_level_t levels[] = {VELO_HASH_FAST, VELO_HASH_PROCESS,
                                        VELO_HASH_CONTAINER};
    for (size_t l = 0; l < 3; l++) {
        velo_hash_setup(levels[l], true, 0);
        velo_list_i64 *s = velo_cgset_new(&g_arena, (const int64_t *)0, 0);
        for (uint64_t i = 1; i <= 20000; i++) {
            velo_cgset_add(&g_arena, s, unmix64(i << 24));
        }
        TEST_ASSERT_EQUAL_INT64(20000, s->velo__len);
        TEST_ASSERT_NOT_NULL(s->velo__index);
        bool rekeyed = velo_cgkeyed_keyed(s->velo__index) &&
                       velo_cgkeyed_guard_len(s->velo__index) != 0;
        /* PROCESS places under the fixed seed: deterministic. CONTAINER
         * places under a key drawn from the container's address, so the
         * guard may fire on a rare long chain of honest placement (about 1
         * run in 18000, ASLR-dependent): only FAST and PROCESS are exact. */
        if (levels[l] != VELO_HASH_CONTAINER) {
            TEST_ASSERT_EQUAL(levels[l] == VELO_HASH_FAST, rekeyed);
        }
        TEST_ASSERT_TRUE(
            velo_cgset_i64_contains(s, unmix64(UINT64_C(7) << 24)));
    }
    velo_hash_state = saved;
}

/* The Dict[int, V] twin: velo_cgdict_ii_set / _find / _new / _dup keep the
 * key column a keyed body under the int rules; values stay parallel. */
static void
test_int_dict_is_a_keyed_body(void)
{
    velo_cgdict_ii *d = new_dict();
    for (int64_t i = -200; i < 200; i++) {
        velo_cgdict_ii_set(&g_arena, d, i * 3, i);
    }
    velo_cgdict_ii_set(&g_arena, d, 9, 1000); /* an update in place */
    TEST_ASSERT_EQUAL_INT64(400, d->velo__len);
    TEST_ASSERT_NOT_NULL(d->velo__hashes);
    TEST_ASSERT_NOT_NULL(d->velo__index);
    TEST_ASSERT_EQUAL_INT64(-600, d->velo__keys[0]); /* insertion order */
    for (int64_t i = -200; i < 200; i++) {
        int64_t at = velo_cgdict_ii_find(d, i * 3);
        TEST_ASSERT_EQUAL_INT64(i + 200, at);
        TEST_ASSERT_EQUAL_INT64(velo_cgkeyed_int_hash(i * 3),
                                d->velo__hashes[at]);
        TEST_ASSERT_EQUAL_INT64(i == 3 ? 1000 : i, d->velo__values[at]);
    }
    TEST_ASSERT_EQUAL_INT64(-1, velo_cgdict_ii_find(d, 1));
    velo_cgdict_ii *c = velo_cgdict_ii_dup(&g_arena, d);
    TEST_ASSERT_EQUAL_INT64(400, c->velo__len);
    TEST_ASSERT_NOT_NULL(c->velo__index);
    TEST_ASSERT_EQUAL_INT64(1000, velo_cgdict_ii_get(c, 9, &g_err));
    TEST_ASSERT_EQUAL_INT64(-1, velo_cgdict_ii_find(c, 1));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
}

/* --- gitea #533 S3: the native str-keyed Set[str] / Dict[str, V] --------- */

/* A fresh arena string over @p n bytes at @p b (velo_cgstr_lit aliases the
 * bytes; every probe below passes static storage). */
static velo_cgstr *
str_of(const char *b, int64_t n)
{
    velo_cgstr *s = velo_cgstr_lit(&g_arena, b, n);
    TEST_ASSERT_TRUE(s != &velo_cg_oom_str);
    return s;
}

/* The emitted C's str-key record hashes by velo_lang_hash_bytes and compares
 * by velo_cgstr_span_eq -- the pair the VM's record calls too
 * (test_lang_keyed_counts' test_vm_str_key_rules_are_the_shared_ones), so one
 * rule set serves both backends. The probes include a pair differing only in
 * the LAST byte and a pair of equal length, so a hash that skips a byte or an
 * equality that compares lengths alone fails here. */
static void
test_str_key_rules_are_the_shared_ones(void)
{
    static const struct {
        const char *b;
        int64_t n;
    } keys[] = {{"", 0},     {"a\0b", 3}, {"a\0c", 3},
                {"key1", 4}, {"key2", 4}, {"ab", 2},
                {"cd", 2},   {"abc", 3},  {"\xc3\xa9", 2}};
    enum { NKEYS = sizeof keys / sizeof keys[0] };
    const velo_cgkeyed_ops *ops = velo_cgkeyed_str_ops();
    for (int i = 0; i < NKEYS; i++) {
        velo_cgstr *a = str_of(keys[i].b, keys[i].n);
        int64_t h = 0;
        TEST_ASSERT_TRUE(
            ops->velo__hash(ops->velo__ctx, (int64_t)(uintptr_t)a, &h));
        TEST_ASSERT_EQUAL_INT64(
            velo_lang_hash_bytes(keys[i].b, (size_t)keys[i].n), h);
        TEST_ASSERT_EQUAL_INT64(velo_cghash_str(a), h); /* == hash(s) */
        for (int j = 0; j < NKEYS; j++) {
            velo_cgstr *b = str_of(keys[j].b, keys[j].n); /* a distinct ptr */
            bool same = i != j; /* the callback must overwrite it */
            TEST_ASSERT_TRUE(ops->velo__eq(ops->velo__ctx,
                                           (int64_t)(uintptr_t)a,
                                           (int64_t)(uintptr_t)b, &same));
            TEST_ASSERT_EQUAL(i == j, same);
        }
    }
    TEST_ASSERT_TRUE(ops->velo__hash != velo_cgkeyed_int_ops()->velo__hash);
    /* A None slot (gitea #561: unreachable past the checker, defined here):
     * hashes as 0, equals only None -- never the empty string. */
    velo_cgstr *empty = str_of("", 0);
    int64_t nh = -1;
    bool nsame = true;
    TEST_ASSERT_TRUE(ops->velo__hash(ops->velo__ctx, 0, &nh));
    TEST_ASSERT_EQUAL_INT64(0, nh);
    TEST_ASSERT_TRUE(ops->velo__eq(ops->velo__ctx, 0, 0, &nsame));
    TEST_ASSERT_TRUE(nsame);
    TEST_ASSERT_TRUE(
        ops->velo__eq(ops->velo__ctx, 0, (int64_t)(uintptr_t)empty, &nsame));
    TEST_ASSERT_FALSE(nsame);
    TEST_ASSERT_TRUE(
        ops->velo__eq(ops->velo__ctx, (int64_t)(uintptr_t)empty, 0, &nsame));
    TEST_ASSERT_FALSE(nsame);
}

/* A body that holds members but has no index or hashes (never one these
 * functions built) is refused by the bulk filter, untouched, never
 * dereferenced. */
static void
test_bulk_filter_refuses_a_body_without_an_index(void)
{
    int64_t items[2] = {1, 2};
    velo_list_i64 bare = {0};
    bare.velo__items = items;
    bare.velo__len = 2;
    const int64_t one[] = {1};
    velo_list_i64 *src = velo_cgset_new(&g_arena, one, 1);
    velo_arena_t scratch;
    velo_arena_init(&scratch, 0);
    TEST_ASSERT_EQUAL_INT(VELO_CGKEYED_OOM, velo_cgkeyed_bulk_apply(
                                                &g_arena, &scratch, &bare, src,
                                                VELO_CGKEYED_BULK_INTERSECT,
                                                velo_cgkeyed_int_ops()));
    TEST_ASSERT_EQUAL_INT64(2, bare.velo__len);
    TEST_ASSERT_EQUAL_INT64(1, items[0]);
    velo_arena_fini(&scratch);
}

/* The COUNT rule under the real str rules: 64 keys that differ only in their
 * trailing digits never share a hash, so building the set runs NO equality and
 * each hit lookup runs exactly ONE (against its own key) -- a hash that
 * dropped a byte would collide "k10".."k19" and compare along the chain. The
 * counting record wraps velo_cgkeyed_str_ops' own callbacks. */
static int g_str_eqs;

static bool
str_count_hash(void *ctx, int64_t slot, int64_t *out)
{
    const velo_cgkeyed_ops *o = velo_cgkeyed_str_ops();
    return o->velo__hash(ctx, slot, out);
}

static bool
str_count_eq(void *ctx, int64_t stored, int64_t query, bool *out)
{
    const velo_cgkeyed_ops *o = velo_cgkeyed_str_ops();
    g_str_eqs++;
    return o->velo__eq(ctx, stored, query, out);
}

/* ...and a record that COLLIDES every key (hash 0) while comparing with the
 * real str equality, so only the equality tells two keys apart. */
static bool
str_zero_hash(void *ctx, int64_t slot, int64_t *out)
{
    (void)ctx;
    (void)slot;
    *out = 0;
    return true;
}

static void
test_str_set_counts_under_the_real_rules(void)
{
    static const velo_cgkeyed_ops counting = {str_count_hash, str_count_eq,
                                              NULL};
    static char bufs[64][8];
    velo_cgstr *k[64];
    for (int i = 0; i < 64; i++) {
        int n = snprintf(bufs[i], sizeof bufs[i], "k%d", i);
        k[i] = str_of(bufs[i], n);
    }
    velo_list_i64 *s = new_set();
    g_str_eqs = 0;
    for (int i = 0; i < 64; i++) {
        velo_cgkeyed_set_add(&g_arena, s, (int64_t)(uintptr_t)k[i], &counting,
                             &g_err);
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_EQUAL_INT(0, g_str_eqs); /* no two keys share a hash */
    for (int i = 0; i < 64; i++) {
        /* a distinct pointer with equal bytes is the same member */
        velo_cgstr *q = str_of(bufs[i], (int64_t)strlen(bufs[i]));
        TEST_ASSERT_TRUE(velo_cgkeyed_set_contains(s, (int64_t)(uintptr_t)q,
                                                   &counting, &g_err));
    }
    TEST_ASSERT_EQUAL_INT(64, g_str_eqs); /* exactly one per hit */
    /* All keys colliding: the real equality alone keeps them apart. */
    static const velo_cgkeyed_ops colliding = {str_zero_hash, str_count_eq,
                                               NULL};
    velo_list_i64 *c = new_set();
    velo_cgkeyed_set_add(&g_arena, c, (int64_t)(uintptr_t)str_of("ab", 2),
                         &colliding, &g_err);
    velo_cgkeyed_set_add(&g_arena, c, (int64_t)(uintptr_t)str_of("cd", 2),
                         &colliding, &g_err);
    velo_cgkeyed_set_add(&g_arena, c, (int64_t)(uintptr_t)str_of("ab", 2),
                         &colliding, &g_err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_EQUAL_INT64(2, c->velo__len);
    TEST_ASSERT_FALSE(velo_cgkeyed_set_contains(
        c, (int64_t)(uintptr_t)str_of("ef", 2), &colliding, &g_err));
}

/* A Set[str] built through the emitted C's helpers is a keyed body: hashed,
 * indexed, insertion-ordered, dedup by VALUE; remove rebuilds; the crossing
 * copy (velo_cgset_str_dup) carries the columns AND fresh strings. A LIST of
 * str stays a plain scan (velo_cglist_str_contains). */
static void
test_str_set_is_a_keyed_body(void)
{
    velo_cgstr *src[] = {str_of("b", 1), str_of("a", 1),   str_of("b", 1),
                         str_of("", 0),  str_of("a\0", 2), str_of("a", 1)};
    velo_list_i64 *s = velo_cgset_str_new(&g_arena, src, 6);
    TEST_ASSERT_EQUAL_INT64(4, s->velo__len); /* duplicates dropped */
    TEST_ASSERT_NOT_NULL(s->velo__hashes);
    TEST_ASSERT_NOT_NULL(s->velo__index);
    TEST_ASSERT_TRUE((velo_cgstr *)s->velo__items[0] == src[0]); /* order */
    TEST_ASSERT_TRUE((velo_cgstr *)s->velo__items[1] == src[1]);
    TEST_ASSERT_TRUE((velo_cgstr *)s->velo__items[2] == src[3]);
    TEST_ASSERT_TRUE((velo_cgstr *)s->velo__items[3] == src[4]);
    TEST_ASSERT_TRUE(velo_cgset_str_contains(s, str_of("a\0", 2)));
    TEST_ASSERT_FALSE(velo_cgset_str_contains(s, str_of("a\0b", 3)));
    static char bufs[300][8];
    for (int i = 0; i < 300; i++) {
        int n = snprintf(bufs[i], sizeof bufs[i], "s%d", i);
        velo_cgset_str_add(&g_arena, s, str_of(bufs[i], n));
    }
    TEST_ASSERT_EQUAL_INT64(304, s->velo__len);
    TEST_ASSERT_TRUE(s->velo__index_cap >= 512); /* <= 3/4 full */
    velo_cgset_str_remove(s, str_of("s150", 4), &g_err);
    velo_cgset_str_remove(s, str_of("b", 1), &g_err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_EQUAL_INT64(302, s->velo__len);
    TEST_ASSERT_FALSE(velo_cgset_str_contains(s, str_of("s150", 4)));
    TEST_ASSERT_TRUE(velo_cgset_str_contains(s, str_of("s299", 4)));
    TEST_ASSERT_TRUE((velo_cgstr *)s->velo__items[0] == src[1]); /* order */
    velo_cgset_str_remove(s, str_of("b", 1), &g_err); /* a miss faults */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, g_err);
    g_err = VELO_SUCCESS;
    velo_list_i64 *c = velo_cgset_str_dup(&g_arena, s);
    TEST_ASSERT_EQUAL_INT64(s->velo__len, c->velo__len);
    TEST_ASSERT_NOT_NULL(c->velo__index);
    for (int64_t i = 0; i < s->velo__len; i++) {
        TEST_ASSERT_TRUE(c->velo__items[i] != s->velo__items[i]); /* fresh */
        TEST_ASSERT_TRUE(velo_cgstr_eq((velo_cgstr *)c->velo__items[i],
                                       (velo_cgstr *)s->velo__items[i]));
        TEST_ASSERT_EQUAL_INT64(s->velo__hashes[i], c->velo__hashes[i]);
        TEST_ASSERT_TRUE(
            velo_cgset_str_contains(c, (velo_cgstr *)s->velo__items[i]));
    }
    TEST_ASSERT_TRUE(velo_cgset_str_eq(s, c));
    velo_cgset_str_add(&g_arena, c, str_of("s150", 4));
    TEST_ASSERT_FALSE(velo_cgset_str_eq(s, c));
    velo_list_i64 *l = velo_cglist_i64_new(&g_arena, (const int64_t *)0, 0);
    velo_cglist_i64_append(&g_arena, l, (int64_t)(uintptr_t)src[0]);
    velo_cglist_i64_append(&g_arena, l, (int64_t)(uintptr_t)src[0]);
    TEST_ASSERT_NULL(l->velo__hashes);
    TEST_ASSERT_TRUE(velo_cglist_str_contains(l, str_of("b", 1)));
    TEST_ASSERT_FALSE(velo_cglist_str_contains(l, str_of("a", 1)));
}

/* velo_cgdict_set_ll (a long-lived store): a NEW key is copied into the
 * long-lived arena, a present key keeps its own copy and only its value
 * changes, and the shared OOM dict is never written. The key column stays a
 * valid keyed body (every key found, hashes cached) after a run of mixed hits
 * and misses. */
static void
test_str_dict_set_ll_copies_only_new_keys(void)
{
    velo_arena_t ll;
    velo_arena_init(&ll, 0);
    velo_cgdict *d =
        velo_cgdict_new(&ll, (velo_cgstr **)0, (const int64_t *)0, 0);
    TEST_ASSERT_TRUE(d != &velo_cg_oom_dict);
    static char bufs[300][8];
    for (int i = 0; i < 300; i++) {
        int n = snprintf(bufs[i], sizeof bufs[i], "k%d", i % 100);
        velo_cgstr *k = str_of(bufs[i], n); /* made in the PASS arena */
        velo_cgdict_set_ll(&ll, d, k, i);
        TEST_ASSERT_NOT_NULL(d->velo__values);
        int64_t at = velo_cgdict_find(d, k);
        TEST_ASSERT_TRUE(at >= 0);
        TEST_ASSERT_EQUAL_INT64(i, d->velo__values[at]);
        if (i < 100) {
            TEST_ASSERT_TRUE((velo_cgstr *)d->velo__keys[at] != k); /* copied */
        }
    }
    TEST_ASSERT_EQUAL_INT64(100, d->velo__len);
    TEST_ASSERT_NOT_NULL(d->velo__hashes);
    TEST_ASSERT_NOT_NULL(d->velo__values);
    for (int i = 0; i < 100; i++) {
        char b[8];
        int n = snprintf(b, sizeof b, "k%d", i);
        int64_t at = velo_cgdict_find(d, str_of(b, n));
        TEST_ASSERT_TRUE(at >= 0);
        TEST_ASSERT_EQUAL_INT64(200 + i, d->velo__values[at]);
    }
    /* A present key keeps the stored copy: no second string is made for it. */
    int64_t kept = d->velo__keys[5];
    velo_cgdict_set_ll(&ll, d, str_of("k5", 2), -1);
    TEST_ASSERT_EQUAL_INT64(kept, d->velo__keys[5]);
    TEST_ASSERT_EQUAL_INT64(100, d->velo__len);
    velo_cgdict_set_ll(&ll, &velo_cg_oom_dict, str_of("k5", 2), 1);
    TEST_ASSERT_EQUAL_INT64(0, velo_cg_oom_dict.velo__len);
    velo_arena_fini(&ll);
}

/* velo_cgset_str_add_ll (a long-lived add): a NEW element is copied into the
 * long-lived arena, a present one keeps its stored copy and adds nothing, and
 * the shared OOM set is never written. The element column stays a valid keyed
 * body (every element found, hashes cached) after a run of hits and misses. */
static void
test_str_set_add_ll_copies_only_new_elements(void)
{
    velo_arena_t ll;
    velo_arena_init(&ll, 0);
    velo_list_i64 *s = velo_cglist_i64_new(&ll, (const int64_t *)0, 0);
    TEST_ASSERT_TRUE(s != &velo_cg_oom_list);
    static char bufs[300][8];
    for (int i = 0; i < 300; i++) {
        int n = snprintf(bufs[i], sizeof bufs[i], "e%d", i % 100);
        velo_cgstr *v = str_of(bufs[i], n); /* made in the PASS arena */
        int64_t len = s->velo__len;
        velo_cgset_str_add_ll(&ll, s, v);
        TEST_ASSERT_TRUE(velo_cgset_str_contains(s, v));
        TEST_ASSERT_EQUAL_INT64(i < 100 ? len + 1 : len, s->velo__len);
        if (i < 100) {
            TEST_ASSERT_TRUE((velo_cgstr *)s->velo__items[len] != v);
        }
    }
    TEST_ASSERT_EQUAL_INT64(100, s->velo__len);
    TEST_ASSERT_NOT_NULL(s->velo__hashes);
    for (int i = 0; i < 100; i++) {
        char b[8];
        int n = snprintf(b, sizeof b, "e%d", i);
        TEST_ASSERT_TRUE(velo_cgset_str_contains(s, str_of(b, n)));
        TEST_ASSERT_EQUAL_INT64(velo_lang_hash_bytes(b, (size_t)n),
                                s->velo__hashes[i]);
    }
    int64_t kept = s->velo__items[5];
    velo_cgset_str_add_ll(&ll, s, str_of("e5", 2));
    TEST_ASSERT_EQUAL_INT64(kept, s->velo__items[5]);
    TEST_ASSERT_EQUAL_INT64(100, s->velo__len);
    velo_cgset_str_add_ll(&ll, &velo_cg_oom_list, str_of("e5", 2));
    TEST_ASSERT_EQUAL_INT64(0, velo_cg_oom_list.velo__len);
    velo_arena_fini(&ll);
}

/* The Dict[str, V] twin: velo_cgdict_set / _find / _get / _new / _si_dup
 * keep the key column a keyed body under the str rules; values parallel. */
static void
test_str_dict_is_a_keyed_body(void)
{
    velo_cgdict *d =
        velo_cgdict_new(&g_arena, (velo_cgstr **)0, (const int64_t *)0, 0);
    TEST_ASSERT_TRUE(d != &velo_cg_oom_dict);
    static char bufs[400][8];
    for (int i = 0; i < 400; i++) {
        int n = snprintf(bufs[i], sizeof bufs[i], "d%d", i);
        velo_cgdict_set(&g_arena, d, str_of(bufs[i], n), i);
    }
    velo_cgdict_set(&g_arena, d, str_of("d9", 2), 1000); /* update in place */
    TEST_ASSERT_EQUAL_INT64(400, d->velo__len);
    TEST_ASSERT_NOT_NULL(d->velo__hashes);
    TEST_ASSERT_NOT_NULL(d->velo__index);
    TEST_ASSERT_TRUE(velo_cgstr_eq((velo_cgstr *)d->velo__keys[0],
                                   str_of("d0", 2))); /* insertion order */
    for (int i = 0; i < 400; i++) {
        int64_t at =
            velo_cgdict_find(d, str_of(bufs[i], (int64_t)strlen(bufs[i])));
        TEST_ASSERT_EQUAL_INT64(i, at);
        TEST_ASSERT_EQUAL_INT64(velo_lang_hash_bytes(bufs[i], strlen(bufs[i])),
                                d->velo__hashes[at]);
        TEST_ASSERT_EQUAL_INT64(i == 9 ? 1000 : i, d->velo__values[at]);
    }
    TEST_ASSERT_EQUAL_INT64(-1, velo_cgdict_find(d, str_of("d400", 4)));
    TEST_ASSERT_EQUAL_INT64(0, velo_cgdict_get(d, str_of("x", 1), &g_err));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_RUNTIME, g_err); /* key not found */
    g_err = VELO_SUCCESS;
    velo_cgdict *c = velo_cgdict_si_dup(&g_arena, d);
    TEST_ASSERT_EQUAL_INT64(400, c->velo__len);
    TEST_ASSERT_NOT_NULL(c->velo__index);
    TEST_ASSERT_TRUE(c->velo__keys[5] != d->velo__keys[5]); /* fresh keys */
    TEST_ASSERT_EQUAL_INT64(1000, velo_cgdict_get(c, str_of("d9", 2), &g_err));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, g_err);
    TEST_ASSERT_TRUE(velo_cgdict_eq(d, c));
    velo_list_i64 *ks = velo_cgdict_si_keys(&g_arena, d);
    TEST_ASSERT_EQUAL_INT64(400, ks->velo__len);
    TEST_ASSERT_EQUAL_INT64(d->velo__keys[399], ks->velo__items[399]);
}

/* gitea #556: a Dict[str, V] copy at a task crossing carries the source's
 * CACHED key hashes and re-hashes nothing. The source's hash column is
 * overwritten with a sentinel no hash function would produce; a copy that
 * carries the column shows the sentinels, one that re-hashes each key (the
 * old velo_cgdict_set per entry) shows the true FNV hash. The keys are still
 * fresh strings, in insertion order, with their values. */
static void
test_str_dict_copy_carries_cached_hashes(void)
{
    velo_cgdict *d =
        velo_cgdict_new(&g_arena, (velo_cgstr **)0, (const int64_t *)0, 0);
    static char bufs[100][8];
    for (int i = 0; i < 100; i++) {
        int n = snprintf(bufs[i], sizeof bufs[i], "h%d", i);
        velo_cgdict_set(&g_arena, d, str_of(bufs[i], n), (int64_t)i * 3);
    }
    for (int i = 0; i < 100; i++) {
        d->velo__hashes[i] = 0x5eed0000 + i; /* not any key's real hash */
    }
    velo_cgdict *c = velo_cgdict_si_dup(&g_arena, d);
    TEST_ASSERT_EQUAL_INT64(100, c->velo__len);
    TEST_ASSERT_NOT_NULL(c->velo__index);
    for (int i = 0; i < 100; i++) {
        TEST_ASSERT_EQUAL_INT64(0x5eed0000 + i, c->velo__hashes[i]);
        TEST_ASSERT_TRUE(c->velo__keys[i] != d->velo__keys[i]); /* fresh */
        TEST_ASSERT_TRUE(velo_cgstr_eq((velo_cgstr *)c->velo__keys[i],
                                       (velo_cgstr *)d->velo__keys[i]));
        TEST_ASSERT_EQUAL_INT64(i * 3, c->velo__values[i]);
    }
    /* The entry helper the emitted struct-valued copy calls: same carry. */
    velo_cgdict *e =
        velo_cgdict_new(&g_arena, (velo_cgstr **)0, (const int64_t *)0, 0);
    for (int i = 0; i < 100; i++) {
        velo_cgdict_copy_entry(&g_arena, e, d, i, 7 + i);
    }
    TEST_ASSERT_EQUAL_INT64(100, e->velo__len);
    TEST_ASSERT_EQUAL_INT64(0x5eed0000 + 99, e->velo__hashes[99]);
    TEST_ASSERT_EQUAL_INT64(7 + 42, e->velo__values[42]);
    /* An honest source (real hashes) copies into a dict that still probes. */
    velo_cgdict *h =
        velo_cgdict_new(&g_arena, (velo_cgstr **)0, (const int64_t *)0, 0);
    for (int i = 0; i < 100; i++) {
        velo_cgdict_set(&g_arena, h, str_of(bufs[i], (int64_t)strlen(bufs[i])),
                        i);
    }
    velo_cgdict *hc = velo_cgdict_si_dup(&g_arena, h);
    for (int i = 0; i < 100; i++) {
        TEST_ASSERT_EQUAL_INT64(
            i, velo_cgdict_find(hc, str_of(bufs[i], (int64_t)strlen(bufs[i]))));
    }
    TEST_ASSERT_TRUE(velo_cgdict_eq(h, hc));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_growth_hashes_once_per_add);
    RUN_TEST(test_set_distinct_hashes_sharing_a_chain_never_compare);
    RUN_TEST(test_set_collisions_compare_in_insertion_order);
    RUN_TEST(test_set_collision_order_survives_resize_and_rebuild);
    RUN_TEST(test_dict_collision_order_survives_resize);
    RUN_TEST(test_set_remove_runs_no_further_dunder);
    RUN_TEST(test_set_copy_carries_hashes);
    RUN_TEST(test_dict_growth_update_and_copy_counts);
    RUN_TEST(test_faulting_eq_stops_and_reports);
    RUN_TEST(test_column_stays_parallel_across_growth_and_remove);
    RUN_TEST(test_int_set_is_a_keyed_body);
    RUN_TEST(test_bulk_filter_refuses_a_body_without_an_index);
    RUN_TEST(test_container_level_keys_each_index);
    RUN_TEST(test_unkeyed_index_pays_no_key_words);
    RUN_TEST(test_probe_guard_rekeys_a_clustered_body);
    RUN_TEST(test_probe_guard_rekey_seen_across_threads);
    RUN_TEST(test_probe_guard_bounds_a_constant_hash);
    RUN_TEST(test_probe_guard_ignores_random_keys);
    RUN_TEST(test_chosen_keys_need_the_guard_only_at_fast);
    RUN_TEST(test_int_dict_is_a_keyed_body);
    RUN_TEST(test_str_key_rules_are_the_shared_ones);
    RUN_TEST(test_str_set_counts_under_the_real_rules);
    RUN_TEST(test_str_set_is_a_keyed_body);
    RUN_TEST(test_str_dict_is_a_keyed_body);
    RUN_TEST(test_str_dict_set_ll_copies_only_new_keys);
    RUN_TEST(test_str_set_add_ll_copies_only_new_elements);
    RUN_TEST(test_str_dict_copy_carries_cached_hashes);
    return UNITY_END();
}
