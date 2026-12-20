/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_render.c
 * @brief THE walker (velo/lang/render.h, gitea #547 S1) pinned on its own,
 *        with no backend: hand-built descriptors over hand-built slots and a
 *        stub ops record, so every spelling and every arm of the one copy
 *        both backends call is asserted here as an ABSOLUTE expectation
 *        (parity between two callers of the same code can prove nothing
 *        about the code).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/render.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ---- the stub backend ------------------------------------------------- */

/* A native-shaped list body and dict body the body op reads. */
typedef struct body {
    const int64_t *items;
    const int64_t *values;
    int64_t len;
    const void *record; /* a by-value tuple's record (gitea #653) */
} body_t;

/* A {tag, obj} cell with the object word at +8 (the shape both backends
 * assert beside their cell type). */
typedef struct cell {
    int32_t tag;
    const void *obj;
} cell_t;

typedef struct ops_ctx {
    bool fault_on_struct; /* the next struct render latches a fault */
    bool faulted;
    int str_calls;
    int enum_calls;
    int body_calls;
} ops_ctx_t;

static void
body_of(void *ctx, const velo_lang_render_desc_t *d, int64_t slot,
        velo_lang_render_body_t *out)
{
    ops_ctx_t *c = ctx;
    const body_t *b = (const body_t *)(uintptr_t)slot;
    (void)d;
    c->body_calls++;
    out->velo__items = b->items;
    out->velo__values = b->values;
    out->velo__len = b->len;
    out->velo__record = b->record;
}

/* A struct object is a C string: an empty one declares no `__str__` (the
 * walker then writes the opaque form); any other renders `S<text>`. */
static bool
str_struct(void *ctx, velo_lang_render_sink_t *sink,
           const velo_lang_render_desc_t *d, const void *obj)
{
    ops_ctx_t *c = ctx;
    const char *s = obj;
    (void)d;
    c->str_calls++;
    if (s[0] == '\0') {
        return false;
    }
    if (c->fault_on_struct) {
        c->faulted = true;
        return true; /* "rendered": the fault is the ctx's */
    }
    velo_lang_sink_write(sink, "S", 1);
    velo_lang_sink_write(sink, s, strlen(s));
    return true;
}

static bool
str_enum(void *ctx, velo_lang_render_sink_t *sink,
         const velo_lang_render_desc_t *d, int64_t v)
{
    ops_ctx_t *c = ctx;
    char tmp[32];
    (void)d;
    c->enum_calls++;
    if (v < 0) {
        return false; /* "no string form found": the integer */
    }
    tmp[0] = 'E';
    tmp[1] = (char)('0' + v);
    velo_lang_sink_write(sink, tmp, 2);
    return true;
}

static const char *
obj_name(void *ctx, const void *obj, uint32_t *len)
{
    (void)ctx;
    (void)obj;
    *len = 4;
    return "Conc";
}

static bool
faulted(const void *ctx)
{
    return ((const ops_ctx_t *)ctx)->faulted;
}

static velo_lang_render_ops_t
ops_over(ops_ctx_t *c, bool with_name)
{
    velo_lang_render_ops_t o;
    o.velo__ctx = c;
    o.velo__body_of = body_of;
    o.velo__str_struct = str_struct;
    o.velo__str_enum = str_enum;
    o.velo__obj_name = with_name ? obj_name : NULL;
    o.velo__faulted = faulted;
    return o;
}

static velo_lang_render_desc_t
desc(velo_lang_type_kind_t k)
{
    velo_lang_render_desc_t d;
    memset(&d, 0, sizeof d);
    d.velo__kind = k;
    return d;
}

static const velo_lang_render_desc_t D_INT = {
    VELO_LT_INT, NULL, NULL, NULL, 0, NULL, NULL, 0, NULL, 0, NULL};
static const velo_lang_render_desc_t D_STR = {
    VELO_LT_STRING, NULL, NULL, NULL, 0, NULL, NULL, 0, NULL, 0, NULL};

/* Render one slot into a fresh heap sink and compare. */
static void
assert_render(const velo_lang_render_ops_t *ops,
              const velo_lang_render_desc_t *d, int64_t slot, bool quoted,
              const char *want)
{
    velo_lang_render_sink_t sink = {0};
    velo_lang_render_slot(&sink, ops, d, slot, quoted);
    TEST_ASSERT_FALSE(sink.velo__oom);
    TEST_ASSERT_EQUAL_size_t(strlen(want), sink.velo__len);
    if (sink.velo__len > 0) {
        TEST_ASSERT_EQUAL_MEMORY(want, sink.velo__buf, sink.velo__len);
    }
    velo_lang_render_sink_free_heap(&sink);
}

static int64_t
ptr_slot(const void *p)
{
    return (int64_t)(uintptr_t)p;
}

/* ---- scalars ------------------------------------------------------------ */

void
test_scalars_every_spelling(void)
{
    velo_lang_render_desc_t d;
    assert_render(NULL, &D_INT, -42, false, "-42");
    assert_render(NULL, &D_INT, -42, true, "-42"); /* quoting is a str thing */
    d = desc(VELO_LT_BOOL);
    assert_render(NULL, &d, 1, false, "True");
    assert_render(NULL, &d, 0, false, "False");
    d = desc(VELO_LT_NONE);
    assert_render(NULL, &d, 0, true, "None");
    d = desc(VELO_LT_FLOAT);
    assert_render(NULL, &d, velo_cg_f64_to_slot(2.5), false, "2.5");
    assert_render(NULL, &d, velo_cg_f64_to_slot(-0.0), false, "-0");
    assert_render(NULL, &d, velo_cg_f64_to_slot(100.0), false, "100");
    assert_render(NULL, &d, velo_cg_f64_to_slot(0.1 + 0.2), false,
                  "0.30000000000000004");
    d = desc(VELO_LT_CHAR);
    assert_render(NULL, &d, 'x', false, "x");
    assert_render(NULL, &d, 0x1F600, true, "\"\xF0\x9F\x98\x80\"");
}

void
test_str_quoted_only_when_nested_and_bytes_always_repr(void)
{
    velo_cgstr s = {"a\"b\n", 4};
    velo_lang_render_desc_t d;
    assert_render(NULL, &D_STR, ptr_slot(&s), false, "a\"b\n");
    /* NESTED: the escaped velo literal (DEC-547-6 (b), gitea #547 S5). */
    assert_render(NULL, &D_STR, ptr_slot(&s), true, "\"a\\\"b\\n\"");
    assert_render(NULL, &D_STR, 0, true, "\"\""); /* an unwritten slot */
    /* Every escape class: `\\`, tab, CR, other control bytes and DEL as
     * `\xHH`, while printable ASCII and UTF-8 bytes stay verbatim. */
    velo_cgstr e = {"\\\t\r\x01\x1f\x7f \xc3\xa9~", 10};
    assert_render(NULL, &D_STR, ptr_slot(&e), true,
                  "\"\\\\\\t\\r\\x01\\x1f\\x7f \xc3\xa9~\"");
    assert_render(NULL, &D_STR, ptr_slot(&e), false,
                  "\\\t\r\x01\x1f\x7f \xc3\xa9~"); /* top level: raw */
    velo_lang_render_desc_t dc = desc(VELO_LT_CHAR);
    assert_render(NULL, &dc, '"', true, "\"\\\"\"");
    assert_render(NULL, &dc, '\n', true, "\"\\n\"");
    assert_render(NULL, &dc, '"', false, "\"");
    d = desc(VELO_LT_BYTES);
    velo_cgstr b = {"a\x00\"", 3};
    assert_render(NULL, &d, ptr_slot(&b), false, "b\"a\\x00\\\"\"");
    assert_render(NULL, &d, ptr_slot(&b), true, "b\"a\\x00\\\"\"");
    assert_render(NULL, &d, 0, false, "b\"\"");
}

/* ---- containers --------------------------------------------------------- */

void
test_list_nested_and_empty(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    int64_t xs[2] = {1, 2};
    body_t lb = {xs, NULL, 2};
    velo_lang_render_desc_t dl = desc(VELO_LT_LIST);
    dl.velo__elem = &D_INT;
    assert_render(&ops, &dl, ptr_slot(&lb), false, "[1, 2]");

    velo_cgstr a = {"a", 1};
    int64_t inner_items[1] = {ptr_slot(&a)};
    body_t inner = {inner_items, NULL, 1};
    body_t empty = {NULL, NULL, 0};
    int64_t outer_items[2] = {ptr_slot(&inner), ptr_slot(&empty)};
    body_t outer = {outer_items, NULL, 2};
    velo_lang_render_desc_t ds = desc(VELO_LT_LIST);
    ds.velo__elem = &D_STR;
    velo_lang_render_desc_t dn = desc(VELO_LT_LIST);
    dn.velo__elem = &ds;
    assert_render(&ops, &dn, ptr_slot(&outer), false, "[[\"a\"], []]");
    /* One per container, plus the walker's refresh per element. */
    TEST_ASSERT_EQUAL_INT(9, c.body_calls);

    /* A NULL container slot is None; no ops = the inert placeholder. */
    assert_render(&ops, &dl, 0, false, "None");
    assert_render(NULL, &dl, ptr_slot(&lb), false, "<value>");
}

void
test_tuple_by_position_and_by_value_record(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_cgstr a = {"a", 1};
    int64_t items[2] = {1, ptr_slot(&a)};
    body_t tb = {items, NULL, 2};
    const velo_lang_render_desc_t *pos[2] = {&D_INT, &D_STR};
    velo_lang_render_desc_t dt = desc(VELO_LT_TUPLE);
    dt.velo__elems = pos;
    dt.velo__nelems = 2;
    assert_render(&ops, &dt, ptr_slot(&tb), false, "[1, \"a\"]");

    /* The by-value form (native, S3): positions at byte offsets of a C
     * record, a cell position INLINE (the walker takes its address). */
    struct rec {
        double f;
        cell_t m;
        velo_cgstr *s;
    } r = {2.5, {3, "obj"}, &a};
    const uint32_t offs[3] = {offsetof(struct rec, f), offsetof(struct rec, m),
                              offsetof(struct rec, s)};
    velo_lang_render_desc_t df = desc(VELO_LT_FLOAT);
    velo_lang_render_desc_t dm = desc(VELO_LT_SUM);
    const velo_lang_render_desc_t *rpos[3] = {&df, &dm, &D_STR};
    velo_lang_render_desc_t dr = desc(VELO_LT_TUPLE);
    dr.velo__elems = rpos;
    dr.velo__nelems = 3;
    dr.velo__offsets = offs;
    body_t rb = {NULL, NULL, 3, &r};
    assert_render(&ops, &dr, ptr_slot(&rb), false, "[2.5, Sobj, \"a\"]");

    /* A bool position is ONE byte of the record: with the padding after it
     * deliberately dirty, and the record ending in it, it still reads
     * `False` and nothing past the record. */
    struct brec {
        int64_t a;
        bool b;
    } br;
    memset(&br, 0xA5, sizeof br);
    br.a = 7;
    br.b = false;
    const uint32_t boffs[2] = {offsetof(struct brec, a),
                               offsetof(struct brec, b)};
    velo_lang_render_desc_t dbool = desc(VELO_LT_BOOL);
    const velo_lang_render_desc_t *bpos[2] = {&D_INT, &dbool};
    velo_lang_render_desc_t dbr = desc(VELO_LT_TUPLE);
    dbr.velo__elems = bpos;
    dbr.velo__nelems = 2;
    dbr.velo__offsets = boffs;
    body_t bb = {NULL, NULL, 5, &br}; /* an over-long len is clamped */
    assert_render(&ops, &dbr, ptr_slot(&bb), false, "[7, False]");
    br.b = true;
    assert_render(&ops, &dbr, ptr_slot(&bb), false, "[7, True]");

    /* The per-position WIDTH table (native, gitea #547 S3): a C enum
     * position is its own 4 bytes, read sign-extended, with the bytes after
     * it dirty -- an 8-byte read would splice them into the value; a wide
     * (int64_t) enum position and a bool keep their widths. */
    struct erec {
        int32_t e;
        bool b;
        int64_t w;
    } er;
    memset(&er, 0xA5, sizeof er);
    er.e = -3;
    er.b = true;
    er.w = 5000000000LL;
    const uint32_t eoffs[3] = {offsetof(struct erec, e),
                               offsetof(struct erec, b),
                               offsetof(struct erec, w)};
    const uint8_t ewid[3] = {4, 1, 8};
    velo_lang_render_desc_t denum = desc(VELO_LT_ENUM);
    const velo_lang_render_desc_t *epos[3] = {&denum, &dbool, &denum};
    velo_lang_render_desc_t der = desc(VELO_LT_TUPLE);
    der.velo__elems = epos;
    der.velo__nelems = 3;
    der.velo__offsets = eoffs;
    der.velo__widths = ewid;
    body_t eb = {NULL, NULL, 3, &er};
    assert_render(&ops, &der, ptr_slot(&eb), false, "[-3, True, 5000000000]");
    er.e = 7;
    assert_render(&ops, &der, ptr_slot(&eb), false, "[7, True, 5000000000]");
    /* 1- and 2-byte members sign-extend too (a short C enum). */
    struct srec {
        int8_t a;
        int16_t b;
    } sr = {-1, -300};
    const uint32_t soffs[2] = {offsetof(struct srec, a),
                               offsetof(struct srec, b)};
    const uint8_t swid[2] = {1, 2};
    const velo_lang_render_desc_t *spos[2] = {&denum, &denum};
    velo_lang_render_desc_t dsr = desc(VELO_LT_TUPLE);
    dsr.velo__elems = spos;
    dsr.velo__nelems = 2;
    dsr.velo__offsets = soffs;
    dsr.velo__widths = swid;
    body_t sbb = {NULL, NULL, 2, &sr};
    assert_render(&ops, &dsr, ptr_slot(&sbb), false, "[-1, -300]");

    /* gitea #653: the record is handed over UNTYPED -- a record of narrow
     * members may sit at any address its own alignment allows, so it never
     * rides in the `const int64_t *` column. At an odd address it still
     * reads; an op that hands the
     * record through the column instead (the pre-#653 API) renders the
     * placeholder, never a read through a misaligned int64_t pointer. */
    unsigned char raw[3] = {0xA5, 1, 0};
    const uint32_t uoffs[2] = {0, 1};
    const velo_lang_render_desc_t *upos[2] = {&dbool, &dbool};
    velo_lang_render_desc_t dur = desc(VELO_LT_TUPLE);
    dur.velo__elems = upos;
    dur.velo__nelems = 2;
    dur.velo__offsets = uoffs;
    body_t ub = {NULL, NULL, 2, raw + 1};
    assert_render(&ops, &dur, ptr_slot(&ub), false, "[True, False]");
    body_t old_api = {(const int64_t *)(uintptr_t)&er, NULL, 3, NULL};
    assert_render(&ops, &der, ptr_slot(&old_api), false, "<value>");
}

void
test_dict_set_and_range(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_cgstr k = {"k", 1};
    int64_t keys[2] = {ptr_slot(&k), ptr_slot(&k)};
    int64_t vals[2] = {1, 2};
    body_t db = {keys, vals, 2};
    velo_lang_render_desc_t dd = desc(VELO_LT_DICT);
    dd.velo__key = &D_STR;
    dd.velo__elem = &D_INT;
    assert_render(&ops, &dd, ptr_slot(&db), false, "{\"k\": 1, \"k\": 2}");

    body_t sb0 = {NULL, NULL, 0};
    int64_t es[2] = {3, 4};
    body_t sb = {es, NULL, 2};
    velo_lang_render_desc_t dst = desc(VELO_LT_SET);
    dst.velo__elem = &D_INT;
    assert_render(&ops, &dst, ptr_slot(&sb0), false, "set()");
    assert_render(&ops, &dst, ptr_slot(&sb), true, "{3, 4}");

    int64_t rg[3] = {0, 10, 2};
    body_t rb = {rg, NULL, 3};
    velo_lang_render_desc_t drg = desc(VELO_LT_RANGE);
    assert_render(&ops, &drg, ptr_slot(&rb), false, "range(0, 10, 2)");

    /* A body op that fills nothing (NULL items, a short range, a dict with
     * no value column) renders the placeholder, never a read. */
    body_t none = {NULL, NULL, 3};
    assert_render(&ops, &drg, ptr_slot(&none), false, "<value>");
    body_t short_range = {rg, NULL, 2};
    assert_render(&ops, &drg, ptr_slot(&short_range), false, "<value>");
    body_t novals = {keys, NULL, 2};
    assert_render(&ops, &dd, ptr_slot(&novals), false, "<value>");
}

/* ---- structs, cells, enums --------------------------------------------- */

void
test_struct_none_str_and_opaque_forms(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_lang_render_desc_t d = desc(VELO_LT_STRUCT);
    d.velo__name = "Point";
    d.velo__name_len = 5;
    assert_render(&ops, &d, 0, false, "None");
    assert_render(&ops, &d, ptr_slot("p"), true, "Sp"); /* never quoted */
    assert_render(&ops, &d, ptr_slot(""), false, "#Point");
    assert_render(NULL, &d, ptr_slot("p"), false, "#Point"); /* no ops */
    velo_lang_render_desc_t nameless = desc(VELO_LT_STRUCT);
    assert_render(NULL, &nameless, ptr_slot("p"), false, "#struct");
    /* The ops' concrete name wins over the descriptor's. */
    velo_lang_render_ops_t named = ops_over(&c, true);
    assert_render(&named, &d, ptr_slot(""), false, "#Conc");
    TEST_ASSERT_EQUAL_INT(3, c.str_calls);
}

void
test_sum_cell_forms_and_variant_table(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_lang_render_desc_t d = desc(VELO_LT_SUM);
    d.velo__name = "Shape";
    d.velo__name_len = 5;
    cell_t none = {0, NULL};
    cell_t some = {1, "c"};
    cell_t opaque = {1, ""};
    assert_render(&ops, &d, 0, false, "None");
    assert_render(&ops, &d, ptr_slot(&none), false, "None");
    assert_render(&ops, &d, ptr_slot(&some), true, "Sc");
    assert_render(&ops, &d, ptr_slot(&opaque), false, "#Shape");

    /* With a variant table the cell's tag picks the variant's descriptor:
     * its name for the opaque form. */
    velo_lang_render_desc_t circle = desc(VELO_LT_STRUCT);
    circle.velo__name = "Circle";
    circle.velo__name_len = 6;
    velo_lang_render_desc_t rect = desc(VELO_LT_STRUCT);
    rect.velo__name = "Rect";
    rect.velo__name_len = 4;
    const velo_lang_render_desc_t *vars[2] = {&circle, &rect};
    d.velo__elems = vars;
    d.velo__nelems = 2;
    assert_render(&ops, &d, ptr_slot(&opaque), false, "#Rect");
    cell_t out_of_range = {9, ""};
    assert_render(&ops, &d, ptr_slot(&out_of_range), false, "#Shape");
    velo_lang_render_desc_t dp = desc(VELO_LT_PROTOCOL);
    assert_render(&ops, &dp, ptr_slot(&some), false, "Sc");
}

void
test_enum_string_form_or_integer(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_lang_render_desc_t plain = desc(VELO_LT_ENUM);
    assert_render(&ops, &plain, 3, false, "3"); /* NONE: never asks */
    TEST_ASSERT_EQUAL_INT(0, c.enum_calls);
    velo_lang_render_desc_t named = desc(VELO_LT_ENUM);
    named.velo__enum_form = 2;
    assert_render(&ops, &named, 3, true, "E3");
    assert_render(&ops, &named, -1, false, "-1"); /* the ops declined */
    assert_render(NULL, &named, 3, false, "3");   /* no ops */
    TEST_ASSERT_EQUAL_INT(2, c.enum_calls);
}

/* ---- the fault stop, the line, the placeholders ------------------------- */

void
test_a_fault_stops_the_walk(void)
{
    ops_ctx_t c = {true, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_lang_render_desc_t ds = desc(VELO_LT_STRUCT);
    int64_t items[3] = {ptr_slot("a"), ptr_slot("b"), ptr_slot("c")};
    body_t lb = {items, NULL, 3};
    velo_lang_render_desc_t dl = desc(VELO_LT_LIST);
    dl.velo__elem = &ds;
    /* The first struct latches the fault; nothing after it is written and
     * the second struct is never asked. */
    assert_render(&ops, &dl, ptr_slot(&lb), false, "[");
    TEST_ASSERT_EQUAL_INT(1, c.str_calls);
    TEST_ASSERT_TRUE(c.faulted);

    /* The line stops between arguments too. */
    c.faulted = false;
    c.str_calls = 0;
    const velo_lang_render_desc_t *ds2[2] = {&ds, &D_INT};
    int64_t slots[2] = {ptr_slot("a"), 7};
    velo_lang_render_sink_t sink = {0};
    velo_lang_render_slots(&sink, &ops, ds2, slots, 2);
    TEST_ASSERT_EQUAL_size_t(0, sink.velo__len);
    velo_lang_render_sink_free_heap(&sink);
}

void
test_print_line_is_space_separated_unquoted_with_newline(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_cgstr a = {"a b", 3};
    int64_t xs[1] = {1};
    body_t lb = {xs, NULL, 1};
    velo_lang_render_desc_t dl = desc(VELO_LT_LIST);
    dl.velo__elem = &D_INT;
    const velo_lang_render_desc_t *ds[4] = {&D_INT, &D_STR, &dl, NULL};
    int64_t slots[4] = {1, ptr_slot(&a), ptr_slot(&lb), 0};
    velo_lang_render_sink_t sink = {0};
    velo_lang_render_slots(&sink, &ops, ds, slots, 4);
    TEST_ASSERT_FALSE(sink.velo__oom);
    TEST_ASSERT_EQUAL_size_t(strlen("1 a b [1] <value>\n"), sink.velo__len);
    TEST_ASSERT_EQUAL_MEMORY("1 a b [1] <value>\n", sink.velo__buf,
                             sink.velo__len);
    velo_lang_render_sink_free_heap(&sink);

    /* No descriptors at all: every argument is the placeholder. */
    velo_lang_render_sink_t s2 = {0};
    velo_lang_render_slots(&s2, &ops, NULL, slots, 1);
    TEST_ASSERT_EQUAL_MEMORY("<value>\n", s2.velo__buf, 8);
    velo_lang_render_sink_free_heap(&s2);
}

void
test_opaque_runtime_kinds(void)
{
    velo_lang_render_desc_t d;
    d = desc(VELO_LT_FUTURE);
    assert_render(NULL, &d, 1, false, "<future>");
    d = desc(VELO_LT_CHAN);
    assert_render(NULL, &d, 1, false, "<channel>");
    d = desc(VELO_LT_FILE);
    assert_render(NULL, &d, 1, false, "<file>");
    d = desc(VELO_LT_SOCKET);
    assert_render(NULL, &d, 1, false, "<socket>");
    d = desc(VELO_LT_FUNC);
    assert_render(NULL, &d, 1, false, "<function>");
    d = desc(VELO_LT_ARRAY);
    assert_render(NULL, &d, 1, false, "<value>");
    assert_render(NULL, NULL, 1, false, "<value>");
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
test_sink_grows_on_the_heap_and_latches_oom(void)
{
    velo_lang_render_sink_t sink = {0};
    char big[200];
    memset(big, 'z', sizeof big);
    velo_lang_sink_write(&sink, big, sizeof big);
    velo_lang_sink_write(&sink, "!", 1);
    TEST_ASSERT_FALSE(sink.velo__oom);
    TEST_ASSERT_EQUAL_size_t(201, sink.velo__len);
    TEST_ASSERT_TRUE(sink.velo__cap >= 201);
    TEST_ASSERT_EQUAL_CHAR('!', sink.velo__buf[200]);
    velo_lang_render_sink_free_heap(&sink);

    velo_lang_render_sink_init(&sink, grow_never, NULL);
    velo_lang_sink_write(&sink, "x", 1);
    TEST_ASSERT_TRUE(sink.velo__oom);
    velo_lang_render_slot(&sink, NULL, &D_INT, 5, false); /* dropped */
    TEST_ASSERT_EQUAL_size_t(0, sink.velo__len);
    TEST_ASSERT_NULL(sink.velo__buf);
}

/* The indexed line form a native print site uses (gitea #547 S3): value i
 * renders by table[ix[i]], with the same separators and newline. */
void
test_print_line_by_index_into_a_table(void)
{
    velo_cgstr s = {"hi", 2};
    velo_lang_render_desc_t db = desc(VELO_LT_BOOL);
    const velo_lang_render_desc_t *table[3] = {&D_STR, &D_INT, &db};
    const uint32_t ix[3] = {1, 0, 2};
    const int64_t slots[3] = {-7, ptr_slot(&s), 1};
    velo_lang_render_sink_t sink = {0};
    velo_lang_render_slots_ix(&sink, NULL, table, ix, slots, 3);
    TEST_ASSERT_EQUAL_size_t(11, sink.velo__len);
    TEST_ASSERT_EQUAL_MEMORY("-7 hi True\n", sink.velo__buf, 11);
    velo_lang_render_sink_free_heap(&sink);
    velo_lang_render_slots_ix(&sink, NULL, table, NULL, slots, 0);
    TEST_ASSERT_EQUAL_size_t(1, sink.velo__len);
    TEST_ASSERT_EQUAL_CHAR('\n', sink.velo__buf[0]);
    velo_lang_render_sink_free_heap(&sink);
}

/* The stack-first sink: a short line stays in the caller's buffer (no
 * allocation, release frees nothing), a long one moves to the heap with
 * its bytes intact. */
void
test_stack_first_sink(void)
{
    char stk[8];
    velo_lang_render_sink_t sink;
    velo_lang_render_sink_init_stack(&sink, stk, sizeof stk);
    velo_lang_sink_write(&sink, "abcdef", 6);
    TEST_ASSERT_TRUE(sink.velo__buf == stk);
    TEST_ASSERT_EQUAL_MEMORY("abcdef", stk, 6);
    velo_lang_sink_write(&sink, "ghijk", 5);
    TEST_ASSERT_FALSE(sink.velo__oom);
    TEST_ASSERT_TRUE(sink.velo__buf != stk);
    TEST_ASSERT_EQUAL_size_t(11, sink.velo__len);
    TEST_ASSERT_EQUAL_MEMORY("abcdefghijk", sink.velo__buf, 11);
    velo_lang_sink_write(&sink, "0123456789", 10); /* a heap realloc */
    TEST_ASSERT_EQUAL_MEMORY("abcdefghijk0123456789", sink.velo__buf, 21);
    velo_lang_render_sink_release(&sink);
    TEST_ASSERT_TRUE(sink.velo__buf == stk);
    TEST_ASSERT_EQUAL_size_t(0, sink.velo__len);
    velo_lang_render_sink_release(&sink); /* idempotent: frees nothing */
}

/* Render a sink's contents against @p want, then free the heap sink. */
static void
assert_sink(velo_lang_render_sink_t *sink, const char *want)
{
    TEST_ASSERT_FALSE(sink->velo__oom);
    TEST_ASSERT_EQUAL_size_t(strlen(want), sink->velo__len);
    if (sink->velo__len > 0) {
        TEST_ASSERT_EQUAL_MEMORY(want, sink->velo__buf, sink->velo__len);
    }
    velo_lang_render_sink_free_heap(sink);
}

/* gitea #547 S4: `--print-result`'s line, the one copy both printers call:
 * the walker's scalar spellings and a newline; an ENUM result is its
 * integer (no ops, form NONE); a non-scalar kind writes nothing. */
void
test_result_line(void)
{
    velo_lang_render_sink_t sink = {0};
    TEST_ASSERT_TRUE(velo_lang_render_result_line(&sink, VELO_LT_INT, -7));
    assert_sink(&sink, "-7\n");
    TEST_ASSERT_TRUE(velo_lang_render_result_line(&sink, VELO_LT_ENUM, 256));
    assert_sink(&sink, "256\n");
    TEST_ASSERT_TRUE(velo_lang_render_result_line(
        &sink, VELO_LT_FLOAT, velo_cg_f64_to_slot(0.1 + 0.2)));
    assert_sink(&sink, "0.30000000000000004\n");
    TEST_ASSERT_TRUE(velo_lang_render_result_line(&sink, VELO_LT_BOOL, 1));
    assert_sink(&sink, "True\n");
    TEST_ASSERT_TRUE(velo_lang_render_result_line(&sink, VELO_LT_NONE, 0));
    assert_sink(&sink, "None\n");
    TEST_ASSERT_TRUE(velo_lang_render_result_line(&sink, VELO_LT_CHAR, 0xE4));
    assert_sink(&sink, "\xc3\xa4\n");
    TEST_ASSERT_FALSE(velo_lang_render_result_line(&sink, VELO_LT_LIST, 0));
    TEST_ASSERT_EQUAL_size_t(0, sink.velo__len);
    velo_lang_render_sink_free_heap(&sink);
}

/* gitea #547 S4: main's error line, the one copy both backends call:
 * `Name: <__str__>` through the ops; the opaque `#Name` with no `__str__`
 * and when the `__str__` FAULTS (what it wrote is discarded). */
void
test_main_error_line(void)
{
    ops_ctx_t c = {false, false, 0, 0, 0};
    velo_lang_render_ops_t ops = ops_over(&c, false);
    velo_lang_render_desc_t d = desc(VELO_LT_STRUCT);
    d.velo__name = "Oops";
    d.velo__name_len = 4;
    velo_lang_render_sink_t sink = {0};
    velo_lang_render_main_error(&sink, &ops, &d, "boom", true, NULL);
    assert_sink(&sink, "Oops: Sboom");
    velo_lang_render_main_error(&sink, &ops, &d, "boom", false, NULL);
    assert_sink(&sink, "#Oops");
    TEST_ASSERT_EQUAL_INT(1, c.str_calls); /* no `__str__`: never asked */
    c.fault_on_struct = true;
    velo_lang_render_main_error(&sink, &ops, &d, "boom", true, NULL);
    assert_sink(&sink, "#Oops");
    /* an ambient error struct: `Name: <first str field>`, no `__str__` asked */
    static const velo_cgstr text = {"EOF when reading a line", 23};
    c.fault_on_struct = false;
    c.str_calls = 0;
    velo_lang_render_main_error(&sink, &ops, &d, "boom", false, &text);
    assert_sink(&sink, "Oops: EOF when reading a line");
    TEST_ASSERT_EQUAL_INT(0, c.str_calls);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_scalars_every_spelling);
    RUN_TEST(test_str_quoted_only_when_nested_and_bytes_always_repr);
    RUN_TEST(test_list_nested_and_empty);
    RUN_TEST(test_tuple_by_position_and_by_value_record);
    RUN_TEST(test_dict_set_and_range);
    RUN_TEST(test_struct_none_str_and_opaque_forms);
    RUN_TEST(test_sum_cell_forms_and_variant_table);
    RUN_TEST(test_enum_string_form_or_integer);
    RUN_TEST(test_a_fault_stops_the_walk);
    RUN_TEST(test_print_line_is_space_separated_unquoted_with_newline);
    RUN_TEST(test_opaque_runtime_kinds);
    RUN_TEST(test_sink_grows_on_the_heap_and_latches_oom);
    RUN_TEST(test_print_line_by_index_into_a_table);
    RUN_TEST(test_stack_first_sink);
    RUN_TEST(test_result_line);
    RUN_TEST(test_main_error_line);
    return UNITY_END();
}
