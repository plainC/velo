/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The shared derived dunders of velo/lang/cgstruct.h (gitea #560 S5), pinned
 * ABSOLUTELY over a hand-built layout: both backends call these three
 * routines, so a parity case cannot see a change to them (the two sides move
 * together). The hash's fold, the per-kind equality rules and the `__str__`
 * format each get an expectation spelled here, independently of the
 * routine; `test_hash_matches_the_recorded_value` holds the number the
 * synthesized-method VM printed for the same struct before S5 landed. */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/hashkey.h" /* velo_hash_setup: the recorded FAST value */
#include "velo/lang/cgstruct.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* A native-shaped record: 8-byte members, a 4-byte enum member read through
 * the ops callback (the emitted C's width), a {tag, obj} cell. */
typedef struct cell {
    int32_t tag;
    const void *obj;
} cell_t;

typedef struct every {
    int64_t i;
    double f;
    int64_t b;
    int32_t e; /* the C `enum` member: 4 bytes */
    velo_cgstr *s;
    int64_t ch;
    const void *p;
    cell_t m;
} every_t;

static const velo_lang_type_kind_t every_kinds[8] = {
    VELO_LT_INT,    VELO_LT_FLOAT, VELO_LT_BOOL,   VELO_LT_ENUM,
    VELO_LT_STRING, VELO_LT_CHAR,  VELO_LT_STRUCT, VELO_LT_SUM};
static const uint32_t every_offsets[8] = {
    offsetof(every_t, i), offsetof(every_t, f), offsetof(every_t, b),
    offsetof(every_t, e), offsetof(every_t, s), offsetof(every_t, ch),
    offsetof(every_t, p), offsetof(every_t, m)};
static const velo_cgstruct_layout every_layout = {"Every", 5, 8, every_kinds,
                                                  every_offsets};

/* The test's ops: the enum through its 4-byte member; a struct field equal
 * when its first byte matches (a stand-in for a field type's `__eq__`), a
 * `fault` flag that makes the callback report a fault; a struct field
 * rendered as `H<first byte>`, an enum as `A`/`B`. */
typedef struct ops_ctx {
    bool fault;
    int eq_calls;
    int str_calls;
} ops_ctx_t;

static int64_t
enum_i64(void *ctx, const velo_cgstruct_layout *l, uint32_t i, const void *obj)
{
    (void)ctx;
    int32_t v;
    memcpy(&v, (const char *)obj + l->velo__offsets[i], sizeof v);
    return v;
}

static bool
struct_eq(void *ctx, const velo_cgstruct_layout *l, uint32_t i, const void *a,
          const void *b, bool *out)
{
    ops_ctx_t *c = ctx;
    c->eq_calls++;
    if (c->fault) {
        return false;
    }
    if (l->velo__kinds[i] == VELO_LT_SUM) {
        /* a sum field: the two cells; compare their objects the same way */
        memcpy((void *)&a, (const char *)a + 8, sizeof a);
        memcpy((void *)&b, (const char *)b + 8, sizeof b);
    }
    *out = *(const char *)a == *(const char *)b;
    return true;
}

static bool
field_str(void *ctx, const velo_cgstruct_layout *l, uint32_t i, const void *obj,
          velo_cgstruct_sb *sb)
{
    ops_ctx_t *c = ctx;
    c->str_calls++;
    if (c->fault) {
        return false;
    }
    if (l->velo__kinds[i] == VELO_LT_ENUM) {
        velo_cgstruct_sb_put(sb, enum_i64(ctx, l, i, obj) == 0 ? "A" : "B", 1);
        return true;
    }
    /* a sum field's cell: its object is the second word */
    bool sum = l->velo__kinds[i] == VELO_LT_SUM;
    const char *p;
    memcpy((void *)&p, (const char *)obj + l->velo__offsets[i] + (sum ? 8 : 0),
           sizeof p);
    char txt[2] = {sum ? 'S' : 'H', *p};
    velo_cgstruct_sb_put(sb, txt, 2);
    return true;
}

static velo_cgstruct_ops
ops_over(ops_ctx_t *c)
{
    velo_cgstruct_ops o = {c, struct_eq, enum_i64, field_str};
    return o;
}

static velo_cgstr
cgstr_of(const char *s)
{
    velo_cgstr r = {s, (int64_t)strlen(s)};
    return r;
}

static every_t
sample(velo_cgstr *s, const void *p)
{
    every_t e;
    memset(&e, 0, sizeof e);
    e.i = 1;
    e.f = -0.0;
    e.b = 1;
    e.e = 1;
    e.s = s;
    e.ch = 'x';
    e.p = p;
    e.m.tag = 7;
    e.m.obj = p;
    return e;
}

/* ---- __eq__ ------------------------------------------------------------- */

void
test_eq_every_kind_and_each_kind_can_differ(void)
{
    velo_cgstr s1 = cgstr_of("k");
    velo_cgstr s2 = cgstr_of("k"); /* equal content, distinct pointer */
    velo_cgstr s3 = cgstr_of("kk");
    const char obj_a[2] = {'a', 0};
    const char obj_b[2] = {'a', 0}; /* a distinct present field: callback */
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    every_t a = sample(&s1, obj_a);
    every_t b = sample(&s2, obj_a);
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
    TEST_ASSERT_EQUAL_INT(1, c.eq_calls); /* the struct field asked once */

    every_t d = b;
    d.i = 2;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.f = 0.0; /* -0.0 == 0.0 */
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d.f = 1.5;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.b = 0;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.e = 0; /* the enum through the 4-byte callback */
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.s = &s3;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.ch = 'y';
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.p = obj_b; /* both present, first bytes equal: the callback says so */
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    /* the cell: two present objects of one tag ask the backend (the sum's
     * `==`), which answers equal here and unequal for another first byte */
    d.m.obj = obj_b;
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    const char obj_c[2] = {'c', 0};
    d.m.obj = obj_c;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
    d = b;
    d.m.tag = 8; /* same object, different tag */
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &d, &ops));
}

void
test_eq_nan_is_unequal_to_itself(void)
{
    velo_cgstr s = cgstr_of("k");
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    every_t a = sample(&s, NULL);
    a.f = NAN;
    every_t b = a;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
    a.f = INFINITY;
    b.f = INFINITY;
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
}

void
test_eq_struct_field_none_safety_and_a_faulting_dunder(void)
{
    velo_cgstr s = cgstr_of("k");
    const char obj[2] = {'a', 0};
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    every_t a = sample(&s, NULL);
    every_t b = sample(&s, NULL);
    /* Both None: equal, and the callback is not asked. */
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
    TEST_ASSERT_EQUAL_INT(0, c.eq_calls);
    b.p = obj; /* one None: unequal, callback not asked */
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &b, &a, &ops));
    TEST_ASSERT_EQUAL_INT(0, c.eq_calls);
    a.p = obj;
    c.fault = true; /* the field's dunder faults: false, the walk stops */
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
    TEST_ASSERT_EQUAL_INT(1, c.eq_calls);
    /* A NULL struct_eq callback is identity. */
    ops.velo__struct_eq = NULL;
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
    const char other[2] = {'a', 0};
    b.p = other;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&every_layout, &a, &b, &ops));
}

void
test_eq_bytes_by_content_and_none_cells_by_object(void)
{
    /* A bytes field compares by content (the str arm), and two None cells
     * are equal whatever their tags (a widened None keeps its variant's
     * tag): the two rows a review plant showed parity cannot see. */
    static const velo_lang_type_kind_t k[2] = {VELO_LT_BYTES, VELO_LT_SUM};
    static const uint32_t off[2] = {0, 8};
    const velo_cgstruct_layout l = {"R", 1, 2, k, off};
    velo_cgstruct_ops ops = {NULL, NULL, NULL, NULL};
    velo_cgstr b1 = cgstr_of("ab");
    velo_cgstr b2 = cgstr_of("ab");
    velo_cgstr b3 = cgstr_of("ac");
    struct {
        velo_cgstr *by;
        cell_t m;
    } a = {&b1, {3, NULL}}, b = {&b2, {4, NULL}};
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&l, &a, &b, &ops));
    b.by = &b3;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&l, &a, &b, &ops));
    b.by = &b2;
    b.m.obj = &b3; /* one None cell, one present */
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&l, &a, &b, &ops));
    /* The fold steps once per field: the (unhashable) cell contributes 0. */
    TEST_ASSERT_EQUAL_INT64(
        (int64_t)(((uint64_t)17 * 31 +
                   (uint64_t)velo_lang_hash_bytes("ab", 2)) *
                  31),
        velo_cgstruct_derived_hash(&l, &a, &ops));
}

void
test_eq_null_enum_callback_reads_the_slot(void)
{
    /* The VM's default: an enum is its 8-byte slot. */
    static const velo_lang_type_kind_t k[1] = {VELO_LT_ENUM};
    static const uint32_t off[1] = {0};
    const velo_cgstruct_layout l = {"E", 1, 1, k, off};
    velo_cgstruct_ops ops = {NULL, NULL, NULL, NULL};
    int64_t a = 5;
    int64_t b = 5;
    TEST_ASSERT_TRUE(velo_cgstruct_derived_eq(&l, &a, &b, &ops));
    b = 6;
    TEST_ASSERT_FALSE(velo_cgstruct_derived_eq(&l, &a, &b, &ops));
    TEST_ASSERT_EQUAL_INT64(
        (int64_t)((uint64_t)17 * 31 + (uint64_t)velo_lang_hash_i64(5)),
        velo_cgstruct_derived_hash(&l, &a, &ops));
}

/* ---- __hash__ ----------------------------------------------------------- */

/* `Key(1, True, 'x', Color.GREEN, Named.A, "k")` of
 * tests/lang_cases/codegen/02_structs_enums_match.velo's
 * derive_shared_every_kind: int, bool, char, two enums, str. */
typedef struct key {
    int64_t i;
    int64_t b;
    int64_t ch;
    int32_t c;
    int32_t n;
    velo_cgstr *s;
} keyrec_t;

static const velo_lang_type_kind_t key_kinds[6] = {
    VELO_LT_INT,  VELO_LT_BOOL, VELO_LT_CHAR,
    VELO_LT_ENUM, VELO_LT_ENUM, VELO_LT_STRING};
static const uint32_t key_offsets[6] = {
    offsetof(keyrec_t, i), offsetof(keyrec_t, b), offsetof(keyrec_t, ch),
    offsetof(keyrec_t, c), offsetof(keyrec_t, n), offsetof(keyrec_t, s)};
static const velo_cgstruct_layout key_layout = {"Key", 3, 6, key_kinds,
                                                key_offsets};

void
test_layout_carried_is_the_admitted_kind_set(void)
{
    TEST_ASSERT_TRUE(velo_cgstruct_layout_carried(&every_layout));
    TEST_ASSERT_TRUE(velo_cgstruct_layout_carried(&key_layout));
    static const velo_lang_type_kind_t k[2] = {VELO_LT_INT, VELO_LT_LIST};
    static const uint32_t off[2] = {0, 8};
    const velo_cgstruct_layout l = {"C", 1, 2, k, off};
    TEST_ASSERT_FALSE(velo_cgstruct_layout_carried(&l));
    TEST_ASSERT_FALSE(velo_cgstruct_kind_carried(VELO_LT_TUPLE));
    TEST_ASSERT_FALSE(velo_cgstruct_kind_carried(VELO_LT_DICT));
    TEST_ASSERT_FALSE(velo_cgstruct_kind_carried(VELO_LT_SET));
    TEST_ASSERT_TRUE(velo_cgstruct_kind_carried(VELO_LT_ANY));
}

void
test_hash_folds_every_hashable_kind(void)
{
    velo_cgstr s = cgstr_of("k");
    keyrec_t k = {1, 1, 'x', 1, 0, &s};
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    /* The synthesized `17`, then `acc * 31 + hash(self.f)` per field. */
    uint64_t acc = 17;
    acc = acc * 31u + (uint64_t)velo_lang_hash_i64(1);
    acc = acc * 31u + (uint64_t)velo_lang_hash_i64(1);
    acc = acc * 31u + (uint64_t)velo_lang_hash_i64('x');
    acc = acc * 31u + (uint64_t)velo_lang_hash_i64(1);
    acc = acc * 31u + (uint64_t)velo_lang_hash_i64(0);
    acc = acc * 31u + (uint64_t)velo_lang_hash_bytes("k", 1);
    TEST_ASSERT_EQUAL_INT64((int64_t)acc,
                            velo_cgstruct_derived_hash(&key_layout, &k, &ops));
    /* Each kind moves the hash. */
    keyrec_t d = k;
    d.ch = 'y';
    TEST_ASSERT_NOT_EQUAL(velo_cgstruct_derived_hash(&key_layout, &k, &ops),
                          velo_cgstruct_derived_hash(&key_layout, &d, &ops));
    d = k;
    d.n = 1;
    TEST_ASSERT_NOT_EQUAL(velo_cgstruct_derived_hash(&key_layout, &k, &ops),
                          velo_cgstruct_derived_hash(&key_layout, &d, &ops));
    d = k;
    d.b = 0;
    TEST_ASSERT_NOT_EQUAL(velo_cgstruct_derived_hash(&key_layout, &k, &ops),
                          velo_cgstruct_derived_hash(&key_layout, &d, &ops));
    velo_cgstr s2 = cgstr_of("kk");
    d = k;
    d.s = &s2;
    TEST_ASSERT_NOT_EQUAL(velo_cgstruct_derived_hash(&key_layout, &k, &ops),
                          velo_cgstruct_derived_hash(&key_layout, &d, &ops));
}

void
test_hash_matches_the_recorded_value(void)
{
    /* What the synthesized-method VM printed for `Key(1, True, 'x',
     * Color.GREEN, Named.A, "k").__hash__()` before S5 (and both backends
     * print after it): the one number that pins the routine against the
     * old body's semantics. It is the FAST level's value: a keyed level's
     * depends on the key. */
    const velo_hash_state_t saved = velo_hash_state;
    velo_hash_setup(VELO_HASH_FAST, false, 0);
    velo_cgstr s = cgstr_of("k");
    keyrec_t k = {1, 1, 'x', 1, 0, &s};
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    const int64_t fast = velo_cgstruct_derived_hash(&key_layout, &k, &ops);
    velo_hash_state = saved;
    TEST_ASSERT_EQUAL_INT64(-2118231972600678811LL, fast);
    static const velo_cgstruct_layout empty = {"Empty", 5, 0, NULL, NULL};
    TEST_ASSERT_EQUAL_INT64(17, velo_cgstruct_derived_hash(&empty, &k, &ops));
}

/* ---- __str__ ------------------------------------------------------------ */

static void
sb_assert(const velo_cgstruct_sb *sb, const char *want)
{
    TEST_ASSERT_FALSE(sb->velo__oom);
    TEST_ASSERT_EQUAL_size_t(strlen(want), sb->velo__len);
    TEST_ASSERT_EQUAL_MEMORY(want, sb->velo__buf, strlen(want));
}

void
test_str_format_every_kind(void)
{
    velo_cgstr s = cgstr_of("s");
    const char obj[2] = {'3', 0};
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    every_t a = sample(&s, obj);
    velo_cgstruct_sb sb;
    velo_cgstruct_sb_init(&sb, velo_cgstruct_sb_grow_heap, NULL);
    TEST_ASSERT_TRUE(velo_cgstruct_derived_str(&every_layout, &a, &ops, &sb));
    /* The struct, enum and present sum fields ask the backend (a sum field
     * renders its held variant's form). */
    sb_assert(&sb, "Every(1, -0, True, B, s, x, H3, S3)");
    TEST_ASSERT_EQUAL_INT(3, c.str_calls);
    velo_cgstruct_sb_free_heap(&sb);

    a.f = 2.5;
    a.b = 0;
    a.e = 0;
    a.p = NULL;     /* a None struct field renders None, no callback */
    a.ch = 0x1F600; /* a non-ASCII char: its UTF-8 */
    a.m.obj = NULL; /* a None cell renders None */
    c.str_calls = 0;
    velo_cgstruct_sb_init(&sb, velo_cgstruct_sb_grow_heap, NULL);
    TEST_ASSERT_TRUE(velo_cgstruct_derived_str(&every_layout, &a, &ops, &sb));
    sb_assert(&sb, "Every(1, 2.5, False, A, s, \xF0\x9F\x98\x80, None, None)");
    TEST_ASSERT_EQUAL_INT(1, c.str_calls);
    velo_cgstruct_sb_free_heap(&sb);
}

void
test_str_zero_fields_none_field_kind_and_a_fault(void)
{
    static const velo_cgstruct_layout empty = {"Empty", 5, 0, NULL, NULL};
    ops_ctx_t c = {false, 0, 0};
    velo_cgstruct_ops ops = ops_over(&c);
    velo_cgstruct_sb sb;
    velo_cgstruct_sb_init(&sb, velo_cgstruct_sb_grow_heap, NULL);
    TEST_ASSERT_TRUE(velo_cgstruct_derived_str(&empty, &c, &ops, &sb));
    sb_assert(&sb, "Empty()");
    velo_cgstruct_sb_free_heap(&sb);

    static const velo_lang_type_kind_t k[2] = {VELO_LT_NONE, VELO_LT_STRUCT};
    static const uint32_t off[2] = {0, 8};
    const velo_cgstruct_layout l = {"N", 1, 2, k, off};
    const char obj[2] = {'9', 0};
    struct {
        int64_t none;
        const void *p;
    } v = {0, obj};
    velo_cgstruct_sb_init(&sb, velo_cgstruct_sb_grow_heap, NULL);
    TEST_ASSERT_TRUE(velo_cgstruct_derived_str(&l, &v, &ops, &sb));
    sb_assert(&sb, "N(None, H9)");
    velo_cgstruct_sb_free_heap(&sb);

    c.fault = true; /* the field's __str__ faults: false, text cut there */
    velo_cgstruct_sb_init(&sb, velo_cgstruct_sb_grow_heap, NULL);
    TEST_ASSERT_FALSE(velo_cgstruct_derived_str(&l, &v, &ops, &sb));
    velo_cgstruct_sb_free_heap(&sb);
}

static void *
grow_never(void *ctx, void *old, size_t oldcap, size_t newcap)
{
    (void)ctx;
    (void)old;
    (void)oldcap;
    (void)newcap;
    return NULL;
}

void
test_sb_grows_and_latches_oom(void)
{
    velo_cgstruct_sb sb;
    velo_cgstruct_sb_init(&sb, velo_cgstruct_sb_grow_heap, NULL);
    char big[200];
    memset(big, 'z', sizeof big);
    velo_cgstruct_sb_put(&sb, big, sizeof big);
    velo_cgstruct_sb_put(&sb, "!", 1);
    TEST_ASSERT_FALSE(sb.velo__oom);
    TEST_ASSERT_EQUAL_size_t(201, sb.velo__len);
    TEST_ASSERT_TRUE(sb.velo__cap >= 201);
    TEST_ASSERT_EQUAL_CHAR('!', sb.velo__buf[200]);
    velo_cgstruct_sb_free_heap(&sb);

    velo_cgstruct_sb_init(&sb, grow_never, NULL);
    velo_cgstruct_sb_put(&sb, "x", 1);
    TEST_ASSERT_TRUE(sb.velo__oom);
    TEST_ASSERT_EQUAL_size_t(0, sb.velo__len);
    velo_cgstruct_sb_put(&sb, "y", 1); /* dropped after the latch */
    TEST_ASSERT_EQUAL_size_t(0, sb.velo__len);
    TEST_ASSERT_NULL(sb.velo__buf);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_eq_every_kind_and_each_kind_can_differ);
    RUN_TEST(test_eq_nan_is_unequal_to_itself);
    RUN_TEST(test_eq_struct_field_none_safety_and_a_faulting_dunder);
    RUN_TEST(test_eq_bytes_by_content_and_none_cells_by_object);
    RUN_TEST(test_layout_carried_is_the_admitted_kind_set);
    RUN_TEST(test_eq_null_enum_callback_reads_the_slot);
    RUN_TEST(test_hash_folds_every_hashable_kind);
    RUN_TEST(test_hash_matches_the_recorded_value);
    RUN_TEST(test_str_format_every_kind);
    RUN_TEST(test_str_zero_fields_none_field_kind_and_a_fault);
    RUN_TEST(test_sb_grows_and_latches_oom);
    return UNITY_END();
}
