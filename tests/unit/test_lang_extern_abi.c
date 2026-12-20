/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_extern_abi.c
 * @brief The `@extern` row table CROSS-CHECK (gitea #569 S1,
 *        docs/extern-marshalling-design.md §3.4).
 *
 * include/velo/lang/extern_abi.h is ONE table read by both backends, which
 * makes the two of them agree with each other by construction -- and agree
 * with a WRONG row just as happily. This test is what holds the rows to C
 * itself, walking every row:
 *
 *  - leg 1, rows vs C: sizeof(C) == SIZE, the VM's libffi type has SIZE, the
 *    name table maps NAME to the row, the native spelling is the C token;
 *    and for a fixed list of edge values, the VM's pack -> unpack round trip
 *    (velo_lang_extern_pack_scalar / _unpack_scalar, the code extern_ffi.c
 *    marshals struct fields and Out slots with) equals `(int64_t)(C)v` /
 *    `(double)(C)v` -- the conversion native's emitted C performs, computed
 *    HERE from the row's own token rather than through the VM;
 *  - leg 2, layout model vs C: the VM's modelled offsets
 *    (velo_lang_extern_layout_finish, natural alignment by SIZE) equal
 *    offsetof / sizeof of a real C struct generated from the same field
 *    list;
 *  - coverage: rows + shapes name every velo_extern_ctype_t enumerator once;
 *  - the constant-narrowing verdict's edges (velo_lang_extern_int_wraps,
 *    gitea #631).
 *
 *  - leg 3, the recorded plan (gitea #569 S2): the shape table
 *    (tests/lang_cases/extern_plan.velo, one declaration per shape x
 *    position) dumps to an ABSOLUTE expectation, and the VM's descriptors
 *    and every native lowering (wrappers, trampolines, direct calls) agree
 *    with that plan slot by slot under the recorder (extern_plan_xcheck.c,
 *    which also runs over the whole corpus in test_lang_exit_plan). A plan
 *    that drops a counted buffer's ARRAY_LEN slot fails both halves: the
 *    dump, and native (which fans the buffer out to two C arguments
 *    itself);
 *  - the POS column (the S1 residue): `bool` is no `Out[T]` pointee and no
 *    struct field, a plain `int` no field -- the checker's own rule.
 *
 * Leg 4 (end to end) is the S0 corpus,
 * tests/lang_cases/codegen/23_extern_abi.velo over the fixture library.
 * A planted row (a wrong SIZE) fails legs 1 and 2 here AND
 * extern_abi_struct_widths there.
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/extern_abi.h"
#include "velo/lang/extern_ffi.h"
#include "velo/lang/extern_plan.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"

#include "extern_plan_xcheck.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* --- leg 1: rows vs C ---------------------------------------------------- */

static const int64_t k_int_edges[] = {
    0,
    1,
    -1,
    127,
    128,
    -128,
    -129,
    255,
    256,
    32767,
    32768,
    -32769,
    65535,
    65536,
    INT32_MAX,
    (int64_t)INT32_MAX + 1,
    INT32_MIN,
    (int64_t)UINT32_MAX,
    (int64_t)UINT32_MAX + 1,
    INT64_MAX,
    INT64_MIN,
};

/* Float rows only: an out-of-range float -> integer conversion is UB in C,
 * so the integer rows never see these. 1e40 -> float is out of range too;
 * it is defined (inf) under IEC 60559 / Annex F, which every toolchain this
 * project builds with follows -- and it is the value the S0 corpus sends. */
static const double k_float_edges[] = {0.0,    0.1,     -2.5,
                                       1.0e40, -1.0e40, 1.0e300};

/* The VM path for one value: pack into a C-layout slot, unpack it back. */
static velo_lang_value_t
vm_round_trip(velo_extern_ctype_t ct, velo_lang_value_t v)
{
    unsigned char slot[16];
    memset(slot, 0xA5, sizeof slot); /* garbage around the packed bytes */
    velo_lang_extern_pack_scalar(slot, ct, v);
    return velo_lang_extern_unpack_scalar(slot, ct);
}

/* Per value kind: check one row against C over the edge list. C is the
 * row's own type token, so `(C)v` is native's conversion. */
#define CHECK_VK_INT(ID, C)                                                    \
    do {                                                                       \
        for (size_t i = 0; i < sizeof k_int_edges / sizeof k_int_edges[0];     \
             i++) {                                                            \
            int64_t v = k_int_edges[i];                                        \
            velo_lang_value_t r =                                              \
                vm_round_trip(VELO_EXTERN_##ID, velo_lang_int(v));             \
            TEST_ASSERT_EQUAL_INT64_MESSAGE((int64_t)(C)v, r.as.i, #ID);       \
        }                                                                      \
    } while (0)

#define CHECK_VK_FLOAT(ID, C)                                                  \
    do {                                                                       \
        for (size_t i = 0; i < sizeof k_float_edges / sizeof k_float_edges[0]; \
             i++) {                                                            \
            double v = k_float_edges[i];                                       \
            velo_lang_value_t r =                                              \
                vm_round_trip(VELO_EXTERN_##ID, velo_lang_float(v));           \
            double want = (double)(C)v;                                        \
            TEST_ASSERT_TRUE_MESSAGE(want == r.as.f, #ID);                     \
        }                                                                      \
        velo_lang_value_t n =                                                  \
            vm_round_trip(VELO_EXTERN_##ID, velo_lang_float(NAN));             \
        TEST_ASSERT_TRUE_MESSAGE(isnan(n.as.f), #ID " NaN");                   \
    } while (0)

#define CHECK_VK_BOOL(ID, C)                                                   \
    do {                                                                       \
        for (int b = 0; b <= 1; b++) {                                         \
            velo_lang_value_t r =                                              \
                vm_round_trip(VELO_EXTERN_##ID, velo_lang_bool(b != 0));       \
            TEST_ASSERT_EQUAL_INT_MESSAGE((C)b != 0, r.as.b, #ID);             \
        }                                                                      \
        /* A C boolean that is neither 0 nor 1 reads true (gboolean). */       \
        C wide = (C)1024;                                                      \
        velo_lang_value_t w =                                                  \
            velo_lang_extern_unpack_scalar(&wide, VELO_EXTERN_##ID);           \
        TEST_ASSERT_TRUE_MESSAGE(w.as.b, #ID " 1024");                         \
    } while (0)

#define ROW_LEG1(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                       \
    do {                                                                       \
        TEST_ASSERT_EQUAL_size_t_MESSAGE((size_t)(SIZE), sizeof(C), #ID);      \
        TEST_ASSERT_EQUAL_size_t_MESSAGE(                                      \
            (size_t)(SIZE), velo_lang_extern_ctype_size(VELO_EXTERN_##ID),     \
            #ID);                                                              \
        ROW_FFI_SIZE(ID, SIZE);                                                \
        TEST_ASSERT_EQUAL_INT_MESSAGE(                                         \
            (int)VELO_EXTERN_##ID,                                             \
            velo_lang_extern_scalar_ctype(NAME, (uint32_t)strlen(NAME)), #ID); \
        TEST_ASSERT_EQUAL_STRING_MESSAGE(                                      \
            #C, velo_lang_extern_ctype_c_name(VELO_EXTERN_##ID), #ID);         \
        TEST_ASSERT_EQUAL_STRING_MESSAGE(                                      \
            VELO_EXTERN_VK_##VK##_VELO_C,                                      \
            velo_lang_extern_ctype_velo_c_name(VELO_EXTERN_##ID), #ID);        \
        TEST_ASSERT_EQUAL_INT_MESSAGE(                                         \
            VELO_EXTERN_VK_##VK##_IS_FLOAT,                                    \
            velo_lang_extern_ctype_is_float(VELO_EXTERN_##ID), #ID);           \
        TEST_ASSERT_EQUAL_INT_MESSAGE((FIXED) != 0,                            \
                                      velo_lang_extern_is_fixed_width_name(    \
                                          NAME, (uint32_t)strlen(NAME)),       \
                                      #ID);                                    \
        ROW_SIGNEDNESS(ID, NAME, C);                                           \
        CHECK_VK_##VK(ID, C);                                                  \
        rows++;                                                                \
    } while (0);

/* The C TOKEN's kind against the NAME, so a token of the right size but the
 * wrong signedness (`int16_t` on the u16 row) fails here: the round trip
 * cannot see it, because both of its sides cast with the same token. A `u`
 * name (after a leading `c_`, naming R93) is unsigned, an `f` name (and
 * `float`) floating, every other row a SIGNED integer (`int`, `iN`, and
 * `bool`'s int-width C boolean). */
#define ROW_SIGNEDNESS(ID, NAME, C)                                            \
    do {                                                                       \
        const char *n_ = (NAME);                                               \
        if (strncmp(n_, "c_", 2) == 0) {                                       \
            n_ += 2;                                                           \
        }                                                                      \
        if (n_[0] == 'u') {                                                    \
            TEST_ASSERT_TRUE_MESSAGE((C) - 1 > 0, #ID " unsigned");            \
        } else if (n_[0] == 'f') {                                             \
            TEST_ASSERT_TRUE_MESSAGE((C)0.5 != 0, #ID " floating");            \
        } else {                                                               \
            TEST_ASSERT_TRUE_MESSAGE((C) - 1 < 0, #ID " signed");              \
            TEST_ASSERT_TRUE_MESSAGE((C)0.5 == 0, #ID " integer");             \
        }                                                                      \
    } while (0)

#if defined(VELO_LANG_HAVE_FFI)
#define ROW_FFI_SIZE(ID, SIZE)                                                 \
    TEST_ASSERT_EQUAL_size_t_MESSAGE(                                          \
        (size_t)(SIZE), velo_lang_extern_ctype_ffi_size(VELO_EXTERN_##ID),     \
        #ID " ffi")
#else
#define ROW_FFI_SIZE(ID, SIZE) ((void)0)
#endif

static void
test_extern_abi_rows_vs_c(void)
{
    int rows = 0;
    VELO_EXTERN_SCALAR_ROWS(ROW_LEG1)
    TEST_ASSERT_TRUE(rows >= 12);
}

/* The two non-row spellings resolve where the header says. */
static void
test_extern_abi_name_aliases(void)
{
#define ALIAS_CHECK(NAME, ID)                                                  \
    TEST_ASSERT_EQUAL_INT_MESSAGE(                                             \
        (int)VELO_EXTERN_##ID,                                                 \
        velo_lang_extern_scalar_ctype(NAME, (uint32_t)strlen(NAME)), NAME);    \
    TEST_ASSERT_FALSE_MESSAGE(                                                 \
        velo_lang_extern_is_fixed_width_name(NAME, (uint32_t)strlen(NAME)),    \
        NAME);
    VELO_EXTERN_NAME_ALIASES(ALIAS_CHECK)
#undef ALIAS_CHECK
    TEST_ASSERT_EQUAL_INT(VELO_EXTERN_NOT_SCALAR,
                          velo_lang_extern_scalar_ctype("Foo", 3));
}

/* --- coverage: rows + shapes are the whole enum --------------------------- */

static void
test_extern_abi_rows_and_shapes_cover_the_enum(void)
{
    /* Each enumerator once: a bitmask over the enum's values. */
    uint64_t seen = 0;
    int n = 0;
#define MARK(ID)                                                               \
    TEST_ASSERT_TRUE_MESSAGE((unsigned)VELO_EXTERN_##ID < 64, #ID);            \
    TEST_ASSERT_FALSE_MESSAGE((seen >> (unsigned)VELO_EXTERN_##ID) & 1u,       \
                              #ID " listed twice");                            \
    seen |= (uint64_t)1 << (unsigned)VELO_EXTERN_##ID;                         \
    n++;
#define MARK_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS) MARK(ID)
    VELO_EXTERN_SCALAR_ROWS(MARK_ROW)
    VELO_EXTERN_SHAPES(MARK)
#undef MARK_ROW
#undef MARK
    /* The enum's last enumerator is ULONG; every value below it named. */
    TEST_ASSERT_EQUAL_INT((int)VELO_EXTERN_ULONG + 1, n);
    TEST_ASSERT_EQUAL_UINT64(((uint64_t)1 << n) - 1, seen);
    /* A shape is not a scalar: no C spelling, no velo-facing type. */
#define NOT_SCALAR(ID)                                                         \
    TEST_ASSERT_NULL_MESSAGE(velo_lang_extern_ctype_c_name(VELO_EXTERN_##ID),  \
                             #ID);                                             \
    TEST_ASSERT_NULL_MESSAGE(                                                  \
        velo_lang_extern_ctype_velo_c_name(VELO_EXTERN_##ID), #ID);
    VELO_EXTERN_SHAPES(NOT_SCALAR)
#undef NOT_SCALAR
}

/* --- leg 2: layout model vs C -------------------------------------------- */

/* One C type per row ID (and STR), so a field list can declare a REAL
 * struct and the VM's layout from the SAME list. */
#define ABI_TYPEDEF(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                    \
    typedef C abi_c_##ID;
VELO_EXTERN_SCALAR_ROWS(ABI_TYPEDEF)
#undef ABI_TYPEDEF
typedef const char *abi_c_STR;

#define FIELD_DECL(ID, name) abi_c_##ID name;
#define FIELD_KIND(ID, name)                                                   \
    L.field_kinds[L.nfields] = (uint8_t)VELO_EXTERN_##ID;                      \
    L.field_offsets[L.nfields] = 0;                                            \
    L.nfields++;
#define FIELD_CHECK(ID, name)                                                  \
    TEST_ASSERT_EQUAL_UINT_MESSAGE(offsetof(STRUCT_T, name),                   \
                                   L.field_offsets[fi], #name);                \
    fi++;

/* A probe layout: pr_w (padding after an i8, an f32 between ints). */
#define LAYOUT_W(F) F(I8, s) F(U32, u) F(F32, f) F(U64, big)
/* Every narrow width, descending and ascending alignment. */
#define LAYOUT_MIX(F)                                                          \
    F(I16, a)                                                                  \
    F(I8, b) F(I64, c) F(U16, d) F(F64, e) F(BOOL, g) F(U8, h) F(I32, i)
/* The `struct tm` prefix shape: nine int-width members. */
#define LAYOUT_TM(F)                                                           \
    F(I32, sec)                                                                \
    F(I32, min)                                                                \
    F(I32, hour)                                                               \
    F(I32, mday)                                                               \
    F(I32, mon) F(I32, year) F(I32, wday) F(I32, yday) F(I32, isdst)
/* A str field (a view's `const char *` member) between widths. */
#define LAYOUT_STR(F) F(U8, tag) F(STR, name) F(U32, len)

typedef struct {
    LAYOUT_W(FIELD_DECL)
} lay_w_t;
typedef struct {
    LAYOUT_MIX(FIELD_DECL)
} lay_mix_t;
typedef struct {
    LAYOUT_TM(FIELD_DECL)
} lay_tm_t;
typedef struct {
    LAYOUT_STR(FIELD_DECL)
} lay_str_t;

#define CHECK_LAYOUT(LIST, T)                                                  \
    do {                                                                       \
        velo_extern_struct_layout_t L;                                         \
        memset(&L, 0, sizeof L);                                               \
        LIST(FIELD_KIND)                                                       \
        velo_lang_extern_layout_finish(&L);                                    \
        int fi = 0;                                                            \
        LIST(FIELD_CHECK)                                                      \
        TEST_ASSERT_EQUAL_UINT_MESSAGE(sizeof(T), L.size, #T " size");         \
    } while (0)

static void
test_extern_abi_layout_vs_c(void)
{
#define STRUCT_T lay_w_t
    CHECK_LAYOUT(LAYOUT_W, lay_w_t);
#undef STRUCT_T
#define STRUCT_T lay_mix_t
    CHECK_LAYOUT(LAYOUT_MIX, lay_mix_t);
#undef STRUCT_T
#define STRUCT_T lay_tm_t
    CHECK_LAYOUT(LAYOUT_TM, lay_tm_t);
#undef STRUCT_T
#if UINTPTR_MAX == UINT64_MAX
    /* The model sizes a str field at 8 bytes: true of every 64-bit target
     * this project ships, which is the only place the str leg means it. */
#define STRUCT_T lay_str_t
    CHECK_LAYOUT(LAYOUT_STR, lay_str_t);
#undef STRUCT_T
#endif
}

/* The constant-narrowing verdict (gitea #631, #569 S5): the checker's
 * warning reads velo_lang_extern_int_wraps, so its edges are held here --
 * each width's in-range boundary does not wrap, one past it does (and
 * names the C-side value), a negative never fits an unsigned row (u64
 * included, whose int64 round trip alone is the identity), and `int` /
 * `i64` / float / bool rows never warn. */
static void
test_extern_abi_int_wraps(void)
{
    char buf[32];
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_I8, 127, buf, sizeof buf));
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_I8, -128, buf, sizeof buf));
    TEST_ASSERT_TRUE(
        velo_lang_extern_int_wraps(VELO_EXTERN_I8, 300, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("44", buf);
    TEST_ASSERT_TRUE(
        velo_lang_extern_int_wraps(VELO_EXTERN_I16, -32769, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("32767", buf);
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_U8, 255, buf, sizeof buf));
    TEST_ASSERT_TRUE(
        velo_lang_extern_int_wraps(VELO_EXTERN_U8, 256, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("0", buf);
    TEST_ASSERT_TRUE(
        velo_lang_extern_int_wraps(VELO_EXTERN_U32, -1, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("4294967295", buf);
    TEST_ASSERT_TRUE(
        velo_lang_extern_int_wraps(VELO_EXTERN_U64, -1, buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("18446744073709551615", buf);
    TEST_ASSERT_FALSE(velo_lang_extern_int_wraps(VELO_EXTERN_U64, INT64_MAX,
                                                 buf, sizeof buf));
    TEST_ASSERT_FALSE(velo_lang_extern_int_wraps(VELO_EXTERN_I64, INT64_MIN,
                                                 buf, sizeof buf));
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_INT, -1, buf, sizeof buf));
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_F32, 1 << 30, buf, sizeof buf));
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_BOOL, 7, buf, sizeof buf));
    TEST_ASSERT_FALSE(
        velo_lang_extern_int_wraps(VELO_EXTERN_HANDLE, 7, buf, sizeof buf));
}

/* --- leg 3: the recorded plan (gitea #569 S2) ---------------------------- */

/* The plan of tests/lang_cases/extern_plan.velo's shape table, ABSOLUTE: an
 * independent statement of what each shape occupies, so a plan that both
 * backends follow into the same mistake still fails here. */
static const char k_shapes_plan[] =
    "extern-plan: scalars@11: c-arity 6 velo-arity 6 runtime inline\n"
    "  slot 0: int param 0 arg 0\n"
    "  slot 1: i8 param 1 arg 1\n"
    "  slot 2: u64 param 2 arg 2\n"
    "  slot 3: f32 param 3 arg 3\n"
    "  slot 4: f64 param 4 arg 4\n"
    "  slot 5: bool param 5 arg 5\n"
    "  ret: bool\n"
    "extern-plan: strs@14: c-arity 2 velo-arity 2 runtime inline\n"
    "  slot 0: str param 0 arg 0\n"
    "  slot 1: List[str] param 1 arg 1\n"
    "  ret: str\n"
    "extern-plan: buf@17: c-arity 3 velo-arity 2 runtime inline\n"
    "  slot 0: int param 0 arg 0\n"
    "  slot 1: List[u8] param 1 arg 1\n"
    "  slot 2: array_len param 1\n"
    "  ret: i32\n"
    "extern-plan: wbuf@20: c-arity 3 velo-arity 2 runtime inline\n"
    "  slot 0: Array[U8] param 0 arg 0\n"
    "  slot 1: array_len param 0\n"
    "  slot 2: i16 param 1 arg 1\n"
    "  ret: None\n"
    "extern-plan: reg@23: c-arity 3 velo-arity 2 runtime inline\n"
    "  slot 0: str param 0 arg 0\n"
    "  slot 1: emit_fn param 1 arg 1\n"
    "  slot 2: emit_env param 1\n"
    "  ret: u32\n"
    "extern-plan: outs@26: c-arity 3 velo-arity 1 runtime inline\n"
    "  slot 0: handle param 0 arg 0 (H)\n"
    "  slot 1: handle param 1 out i32\n"
    "  slot 2: handle param 2 out handle (H)\n"
    "  ret: None\n"
    "extern-plan: st@29: c-arity 2 velo-arity 2 runtime inline\n"
    "  slot 0: struct* param 0 arg 0 (P)\n"
    "  slot 1: handle param 1 arg 1 (H)\n"
    "  ret: struct (P)\n"
    "extern-plan: mk@32: c-arity 1 velo-arity 1 runtime inline\n"
    "  slot 0: u32 param 0 arg 0\n"
    "  ret: handle (H)\n"
    "extern-plan: slow@35: c-arity 2 velo-arity 2 runtime complex\n"
    "  slot 0: struct* param 0 arg 0 (P)\n"
    "  slot 1: str param 1 arg 1\n"
    "  ret: f64\n"
    "extern-plan: spin@38: c-arity 3 velo-arity 3 runtime noreturn\n"
    "  slot 0: handle param 0 arg 0 (H)\n"
    "  slot 1: struct* param 1 arg 1 (P)\n"
    "  slot 2: str param 2 arg 2\n"
    "  ret: None\n"
    "extern-plan: worker@41: coroutine\n"
    "  arg 0: int\n"
    "  arg 1: str\n"
    "  arg 2: float\n"
    "  arg 3: bool\n"
    "  arg 4: Chan\n";

/* Read @p f (from its start) into a fresh NUL-terminated buffer. */
static char *
slurp(FILE *f)
{
    TEST_ASSERT_EQUAL_INT(0, fseek(f, 0, SEEK_SET));
    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    TEST_ASSERT_NOT_NULL(buf);
    size_t got;
    while ((got = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += got;
        if (len + 1 == cap) {
            char *nb = realloc(buf, cap * 2);
            TEST_ASSERT_NOT_NULL(nb);
            buf = nb;
            cap *= 2;
        }
    }
    buf[len] = '\0';
    return buf;
}

static void
test_extern_plan_shapes(void)
{
    char *src = velo_case("extern_plan", "extern_plan_shapes");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load_src(src, "extern_plan_shapes", &loaded, &diag),
        diag.msg);
    free(src);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    /* The dump, absolute. */
    velo_lang_extern_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_extern_plan_create(loaded.merged, &plan, NULL));
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(11, velo_lang_extern_plan_print(plan, f));
    char *got = slurp(f);
    fclose(f);
    TEST_ASSERT_EQUAL_STRING(k_shapes_plan, got);
    free(got);
    velo_lang_extern_plan_destroy(plan);
#ifndef NDEBUG
    /* Both backends against the plan, slot by slot (the recorder is
     * compiled into the backends in Debug builds only). */
    const extern_xcheck_stats_t before = *extern_xcheck_stats();
    extern_xcheck_begin("extern_plan_shapes", loaded.merged);
    velo_lang_program_t vm = {0};
    velo_error_code_t vrc =
        velo_lang_compile_program(loaded.merged, &vm, &diag);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(loaded.merged, out, &cdiag);
    fclose(out);
    extern_xcheck_end("extern_plan_shapes", vrc == VELO_SUCCESS,
                      crc == VELO_SUCCESS);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc, cdiag.msg);
    const extern_xcheck_stats_t *after = extern_xcheck_stats();
    /* Every blocking declaration is lowered natively ONCE (a wrapper, a
     * trampoline or the one direct call): a runtime= declaration gets its
     * dispatch trampoline only, no uncalled velo_extwrap_ beside it (gitea
     * #657 item 7; `slow` and `spin` were lowered twice before). */
    TEST_ASSERT_EQUAL_size_t(10,
                             after->native_lowerings - before.native_lowerings);
#ifdef VELO_LANG_HAVE_FFI
    /* And every C argument was compared: the dump's 28 slots on each
     * backend. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, vrc, diag.msg);
    TEST_ASSERT_EQUAL_size_t(10, after->vm_lowerings - before.vm_lowerings);
    TEST_ASSERT_EQUAL_size_t(28 + 28, after->slots - before.slots);
#endif
    /* buf's and wbuf's ARRAY_LEN, reg's EMIT_ENV. */
    TEST_ASSERT_EQUAL_size_t(3, after->native_fanouts - before.native_fanouts);
    if (vrc == VELO_SUCCESS) {
        velo_lang_program_free(&vm);
    }
#endif
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* An arena that cannot hold a marshalled argument skips the C call: a
 * `List[str]` / `List[u8]` / `str` parameter bails to the wrapper's landing
 * pad, where the call used to run on a one-element fallback vector (two
 * parallel arrays then disagreed in length) or on an empty string. The
 * native-only OOM has no VM twin to diff against, so the pin reads the
 * emitted wrapper. */
static void
test_extern_marshal_oom_skips_the_call(void)
{
    char *src = velo_case("extern_plan", "extern_plan_shapes");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load_src(src, "extern_plan_shapes", &loaded, &diag),
        diag.msg);
    free(src);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(loaded.merged, out, &diag), diag.msg);
    char *c = slurp(out);
    fclose(out);
    TEST_ASSERT_NOT_NULL(strstr(c, "velo__extbail:"));
    TEST_ASSERT_NOT_NULL(strstr(c, "velo_cgstr_cstr_checked(velo__arena, "));
    TEST_ASSERT_NOT_NULL(strstr(c, "velo__arr1 = velo_cgalloc(velo__arena,"));
    /* A str-returning wrapper bails to the faulted string, never NULL. */
    TEST_ASSERT_NOT_NULL(strstr(c, "return &velo_cg_oom_str; /* faulted"));
    /* No fallback vector, and no unchecked string copy in a call. */
    TEST_ASSERT_NULL(strstr(c, "velo__arrz"));
    TEST_ASSERT_NULL(strstr(c, "(velo_cgstr_cstr(velo__arena"));
    free(c);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* Leg 3's dotted-handle rows (gitea #657 items 5 and 6): the plan of
 * tests/lang_cases/extern_plan.velo's extern_plan_dotted, ABSOLUTE, over the
 * module written beside it; then both backends against it under the
 * recorder. `x657_dh_mod.i32` is the module's HANDLE named like a row: a
 * handle in every position, never the i32 row. */
static const char k_dotted_mod[] =
    "\"\"\"Dotted-handle fixture module (gitea #657).\"\"\"\n"
    "@extern[header=\"h.h\", name=\"H *\"]\n"
    "struct H\n"
    "\n"
    "@extern[header=\"h.h\", name=\"I *\"]\n"
    "struct i32\n";

static const char k_dotted_plan[] =
    "extern-plan: dmk@5: c-arity 1 velo-arity 1 runtime inline\n"
    "  slot 0: i32 param 0 arg 0\n"
    "  ret: handle (H)\n"
    "extern-plan: duse@8: c-arity 2 velo-arity 1 runtime inline\n"
    "  slot 0: handle param 0 arg 0 (H)\n"
    "  slot 1: handle param 1 out handle (H)\n"
    "  ret: i32\n"
    "extern-plan: dri@11: c-arity 0 velo-arity 0 runtime inline\n"
    "  ret: handle (i32)\n"
    "extern-plan: drow@14: c-arity 2 velo-arity 1 runtime inline\n"
    "  slot 0: handle param 0 arg 0 (i32)\n"
    "  slot 1: handle param 1 out handle (i32)\n"
    "  ret: i32\n";

static void
test_extern_plan_dotted(void)
{
    static const char mod_path[] = "x657_dh_mod.velo";
    FILE *mf = fopen(mod_path, "wb");
    TEST_ASSERT_NOT_NULL(mf);
    TEST_ASSERT_EQUAL_size_t(
        sizeof k_dotted_mod - 1,
        fwrite(k_dotted_mod, 1, sizeof k_dotted_mod - 1, mf));
    TEST_ASSERT_EQUAL_INT(0, fclose(mf));
    char *src = velo_case("extern_plan", "extern_plan_dotted");
    if (src == NULL) {
        (void)remove(mod_path);
        TEST_FAIL_MESSAGE("no extern_plan_dotted case");
    }
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t lrc =
        velo_case_load_src(src, "extern_plan_dotted", &loaded, &diag);
    free(src);
    (void)remove(mod_path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, lrc, diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_extern_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_extern_plan_create(loaded.merged, &plan, NULL));
    FILE *f = tmpfile();
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(4, velo_lang_extern_plan_print(plan, f));
    char *got = slurp(f);
    fclose(f);
    TEST_ASSERT_EQUAL_STRING(k_dotted_plan, got);
    free(got);
    velo_lang_extern_plan_destroy(plan);
#ifndef NDEBUG
    const extern_xcheck_stats_t before = *extern_xcheck_stats();
    extern_xcheck_begin("extern_plan_dotted", loaded.merged);
    velo_lang_program_t vm = {0};
    velo_error_code_t vrc =
        velo_lang_compile_program(loaded.merged, &vm, &diag);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(loaded.merged, out, &cdiag);
    fclose(out);
    extern_xcheck_end("extern_plan_dotted", vrc == VELO_SUCCESS,
                      crc == VELO_SUCCESS);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc, cdiag.msg);
    const extern_xcheck_stats_t *after = extern_xcheck_stats();
    /* Each declaration lowered natively once (a direct call, or the
     * Out[T] wrapper). */
    TEST_ASSERT_EQUAL_size_t(4,
                             after->native_lowerings - before.native_lowerings);
#ifdef VELO_LANG_HAVE_FFI
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, vrc, diag.msg);
    TEST_ASSERT_EQUAL_size_t(4, after->vm_lowerings - before.vm_lowerings);
    /* The dump's 5 slots, once per backend. */
    TEST_ASSERT_EQUAL_size_t(5 + 5, after->slots - before.slots);
#endif
    if (vrc == VELO_SUCCESS) {
        velo_lang_program_free(&vm);
    }
#endif
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* The POS column (gitea #569 S2, the S1 residue): a fixed-width row crosses
 * everywhere, `int` is no struct field, `bool` neither a field nor an
 * `Out[T]` pointee, and no shape is a row. ONE source since gitea #657 item
 * 1: the checker's parameter / return / Out / field rules and the recorded
 * plan both read this column (typecheck_decl.c extern_scalar_spelled), so
 * the checker half is pinned by its refusals (extern_bool_out_refused,
 * extern_struct_plain_int, extern_view_plain_int / _float), not by a second
 * table here. */
static void
test_extern_abi_positions(void)
{
    const unsigned all = VELO_EXTERN_POS_ARG | VELO_EXTERN_POS_RET |
                         VELO_EXTERN_POS_OUT | VELO_EXTERN_POS_FIELD;
    TEST_ASSERT_EQUAL_UINT(all,
                           velo_lang_extern_ctype_positions(VELO_EXTERN_I8));
    TEST_ASSERT_EQUAL_UINT(all,
                           velo_lang_extern_ctype_positions(VELO_EXTERN_F32));
    TEST_ASSERT_EQUAL_UINT(all,
                           velo_lang_extern_ctype_positions(VELO_EXTERN_U64));
    TEST_ASSERT_EQUAL_UINT(VELO_EXTERN_POS_ARG | VELO_EXTERN_POS_RET |
                               VELO_EXTERN_POS_OUT,
                           velo_lang_extern_ctype_positions(VELO_EXTERN_INT));
    TEST_ASSERT_EQUAL_UINT(VELO_EXTERN_POS_ARG | VELO_EXTERN_POS_RET,
                           velo_lang_extern_ctype_positions(VELO_EXTERN_BOOL));
    TEST_ASSERT_EQUAL_UINT(0,
                           velo_lang_extern_ctype_positions(VELO_EXTERN_STR));
    TEST_ASSERT_EQUAL_UINT(
        0, velo_lang_extern_ctype_positions(VELO_EXTERN_STRUCT_PTR));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_extern_abi_rows_vs_c);
    RUN_TEST(test_extern_abi_name_aliases);
    RUN_TEST(test_extern_abi_rows_and_shapes_cover_the_enum);
    RUN_TEST(test_extern_abi_layout_vs_c);
    RUN_TEST(test_extern_abi_int_wraps);
    RUN_TEST(test_extern_abi_positions);
    RUN_TEST(test_extern_plan_shapes);
    RUN_TEST(test_extern_marshal_oom_skips_the_call);
    RUN_TEST(test_extern_plan_dotted);
    extern_xcheck_fini();
    return UNITY_END();
}
