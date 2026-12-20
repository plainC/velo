/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_dtype.c
 * @brief `velo/lang/dtype.h` — the T2 storage-format conversions, bit-exactly.
 *
 * FOUR KINDS OF ASSERTION, and each covers what the others structurally
 * cannot. This is the whole reason the file is as long as it is: the F16/BF16
 * arithmetic is the subtle part of gitea #49 phase T2, it is landed one phase
 * BEFORE anything consumes it, and "it compiled" is not evidence about
 * round-to-nearest-even.
 *
 *  1. **Hand-written vectors with an INDEPENDENT source.** Every expected
 *     encoding below was produced by a Python oracle that knows nothing about
 *     this header, and that oracle itself ran two ways which had to agree: a
 *     brute force over all 2^16 encodings decoded to exact `Fraction`s with
 *     "nearest, ties to even" chosen by exact rational comparison, and — for
 *     F16, for every value in range — CPython's own `struct.pack('>e', ...)`.
 *     The generator is reproduced in the comment above `g_f_vectors`.
 *  2. **An EXHAUSTIVE round trip.** All 65536 F16 encodings and all 65536 BF16
 *     encodings are widened and narrowed again; each must come back identical,
 *     except that a signalling NaN comes back quiet. Hand-written vectors
 *     cannot reach that coverage, and this is what pins the subnormal
 *     normalisation and the whole NaN space.
 *  3. **A DIFFERENTIAL against the compiler.** The F32 arm exists twice — the
 *     compiler's correctly-rounded conversion, and velo_dtype_pack_binary /
 *     unpack_binary through `dtype_software.c` — and they are swept against
 *     each other over a corpus. That is the strongest evidence available for
 *     the software kernel, because the kernel it validates is the SAME code
 *     F16 and BF16 run with different (exp_bits, mant_bits): the hardware
 *     checks the ALGORITHM, the vectors in (1) check the PARAMETERS.
 *  4. **Absolute cases for what the code MEANS** — that integer narrowing
 *     wraps rather than saturating, that the accessors are total on a
 *     mismatched family, that an index is in elements and not bytes.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/dtype.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"

#include "dtype_software.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Small helpers.                                                        */
/* --------------------------------------------------------------------- */

static double
d_of(uint64_t bits)
{
    return velo_dtype_f64_from_bits(bits);
}

static uint64_t
b_of(double v)
{
    return velo_dtype_f64_bits(v);
}

static bool
is_nan(double v)
{
    return v != v;
}

/* --------------------------------------------------------------------- */
/* (4) The table.                                                        */
/* --------------------------------------------------------------------- */

void
test_dtype_table(void)
{
    TEST_ASSERT_EQUAL_UINT(8, velo_dtype_size(VELO_DTYPE_F64));
    TEST_ASSERT_EQUAL_UINT(4, velo_dtype_size(VELO_DTYPE_F32));
    TEST_ASSERT_EQUAL_UINT(2, velo_dtype_size(VELO_DTYPE_F16));
    TEST_ASSERT_EQUAL_UINT(2, velo_dtype_size(VELO_DTYPE_BF16));
    TEST_ASSERT_EQUAL_UINT(8, velo_dtype_size(VELO_DTYPE_I64));
    TEST_ASSERT_EQUAL_UINT(4, velo_dtype_size(VELO_DTYPE_I32));
    TEST_ASSERT_EQUAL_UINT(2, velo_dtype_size(VELO_DTYPE_I16));
    TEST_ASSERT_EQUAL_UINT(1, velo_dtype_size(VELO_DTYPE_I8));
    TEST_ASSERT_EQUAL_UINT(1, velo_dtype_size(VELO_DTYPE_U8));
    TEST_ASSERT_EQUAL_UINT(2, velo_dtype_size(VELO_DTYPE_U16));

    TEST_ASSERT_EQUAL_STRING("BF16", velo_dtype_name(VELO_DTYPE_BF16));
    TEST_ASSERT_EQUAL_STRING("U8", velo_dtype_name(VELO_DTYPE_U8));
    TEST_ASSERT_EQUAL_STRING("U16", velo_dtype_name(VELO_DTYPE_U16));

    TEST_ASSERT_TRUE(velo_dtype_is_float(VELO_DTYPE_BF16));
    TEST_ASSERT_FALSE(velo_dtype_is_float(VELO_DTYPE_I8));
    TEST_ASSERT_FALSE(velo_dtype_is_float(VELO_DTYPE_U8));
    TEST_ASSERT_FALSE(velo_dtype_is_float(VELO_DTYPE_U16));
    TEST_ASSERT_TRUE(velo_dtype_valid(VELO_DTYPE_U16));
}

void
test_dtype_reserved_ids_are_not_dtypes(void)
{
    /* THE HEADROOM IS NOT A DTYPE. The enum is banded — floats [0,8), ints
     * [8,16) — so that FP8 and the unsigned widths can arrive without
     * renumbering; every id in a gap must answer "not a dtype" today, or a
     * caller that trusted the band bounds would read a zero-width element.
     *
     * The gaps are NAMED enumerators, so this list is exhaustive over the two
     * bands and needs no out-of-band integer cast to be complete: every id a
     * `velo_dtype_t` can hold is either a format above or a row here. */
    static const velo_dtype_t reserved[] = {
        VELO_DTYPE_RESERVED_4, VELO_DTYPE_RESERVED_5,  VELO_DTYPE_RESERVED_6,
        VELO_DTYPE_RESERVED_7, VELO_DTYPE_RESERVED_14, VELO_DTYPE_RESERVED_15,
        VELO_DTYPE_LIMIT};
    size_t i;
    for (i = 0; i < sizeof reserved / sizeof reserved[0]; i++) {
        velo_dtype_t d = reserved[i];
        TEST_ASSERT_FALSE(velo_dtype_valid(d));
        TEST_ASSERT_FALSE(velo_dtype_is_float(d));
        TEST_ASSERT_EQUAL_UINT(0, velo_dtype_size(d));
        TEST_ASSERT_NULL(velo_dtype_name(d));
        TEST_ASSERT_EQUAL_INT(VELO_DTYPE_CLASS_NONE, velo_dtype_class(d));
    }
}

void
test_dtype_from_name(void)
{
    velo_dtype_t d = VELO_DTYPE_LIMIT;
    int i;

    /* Every row round-trips through its own name. */
    for (i = 0; i < VELO_DTYPE_LIMIT; i++) {
        const char *n = velo_dtype_name((velo_dtype_t)i);
        if (n == NULL) {
            continue;
        }
        TEST_ASSERT_TRUE(velo_lang_dtype_from_name(n, &d));
        TEST_ASSERT_EQUAL_INT(i, (int)d);
    }

    TEST_ASSERT_TRUE(velo_lang_dtype_from_name("F32", &d));
    TEST_ASSERT_EQUAL_INT(VELO_DTYPE_F32, (int)d);

    /* Not a dtype, and the out parameter is left alone on a miss. */
    d = VELO_DTYPE_I8;
    TEST_ASSERT_FALSE(
        velo_lang_dtype_from_name("f32", &d)); /* case-sensitive */
    TEST_ASSERT_FALSE(velo_lang_dtype_from_name("FP8", &d));
    TEST_ASSERT_FALSE(velo_lang_dtype_from_name("INT4", &d));
    TEST_ASSERT_FALSE(velo_lang_dtype_from_name("", &d));
    TEST_ASSERT_FALSE(velo_lang_dtype_from_name(NULL, &d));
    TEST_ASSERT_EQUAL_INT(VELO_DTYPE_I8, (int)d);

    /* A NULL out is legal — the caller may only want the predicate. */
    TEST_ASSERT_TRUE(velo_lang_dtype_from_name("I16", NULL));
    TEST_ASSERT_TRUE(velo_lang_dtype_from_name("U16", &d));
    TEST_ASSERT_EQUAL_INT(VELO_DTYPE_U16, (int)d);
    TEST_ASSERT_FALSE(velo_lang_dtype_from_name("U32", NULL));
}

void
test_dtype_compute_kind(void)
{
    /* The checker's half of the table: which velo scalar a read widens to.
     * No surface consumes it yet — T3's `Array[...]` bracket is the consumer
     * — so this test is the only thing that names it. */
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_F64));
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_F32));
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_F16));
    TEST_ASSERT_EQUAL_INT(VELO_LT_FLOAT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_BF16));
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_I64));
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_I8));
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_U8));
    TEST_ASSERT_EQUAL_INT(VELO_LT_INT,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_U16));
    /* A reserved id is not a type error waiting to happen — it is ANY. */
    TEST_ASSERT_EQUAL_INT(VELO_LT_ANY,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_RESERVED_5));
    TEST_ASSERT_EQUAL_INT(VELO_LT_ANY,
                          velo_lang_dtype_compute_kind(VELO_DTYPE_LIMIT));
}

/* --------------------------------------------------------------------- */
/* (1) The narrowing vectors.                                            */
/* --------------------------------------------------------------------- */

/* GENERATED BY AN INDEPENDENT ORACLE, not by the code under test. The
 * generator, reproduced so a future reader can regenerate rather than trust:
 *
 *     from fractions import Fraction; import math, struct
 *     def magnitudes(ebits, mbits):        # every NON-NEGATIVE finite
 *         emax = (1 << ebits) - 1; bias = (1 << (ebits - 1)) - 1; out = []
 *         for e in range(emax):
 *             for m in range(1 << mbits):
 *                 v = (Fraction(m, 1 << mbits) * Fraction(2) ** (1 - bias)
 *                      if e == 0 else
 *                      (1 + Fraction(m, 1 << mbits)) * Fraction(2)**(e - bias))
 *                 out.append((v, (e << mbits) | m))
 *         return sorted(out)
 *     def nearest(d, ebits, mbits, mags):
 *         emax = (1 << ebits) - 1
 *         sbit = (1 if math.copysign(1.0, d) < 0 else 0) << (ebits + mbits)
 *         if d == 0.0: return sbit
 *         x = Fraction(abs(d)); ulp = mags[-1][0] - mags[-2][0]
 *         if x >= mags[-1][0] + ulp / 2: return sbit | (emax << mbits)
 *         best = min(abs(v - x) for v, _ in mags)
 *         c = sorted(b for v, b in mags if abs(v - x) == best)
 *         if len(c) > 1: c = [q for q in c if q % 2 == 0] or c
 *         return sbit | c[0]
 *
 * ...cross-checked, for every F16 row in range, against CPython's own
 * `struct.unpack('>H', struct.pack('>e', d))`. The two never disagreed. */
typedef struct {
    uint64_t f64;  /* the input double, by bit pattern */
    uint16_t f16;  /* its IEEE binary16 encoding */
    uint16_t bf16; /* its bfloat16 encoding */
} dtype_vector_t;

static const dtype_vector_t g_f_vectors[] = {
    {UINT64_C(0x0000000000000000), UINT16_C(0x0000), UINT16_C(0x0000)},
    /* zero */
    {UINT64_C(0x8000000000000000), UINT16_C(0x8000), UINT16_C(0x8000)},
    /* negative zero */
    {UINT64_C(0x3ff0000000000000), UINT16_C(0x3c00), UINT16_C(0x3f80)},
    /* one */
    {UINT64_C(0xbff0000000000000), UINT16_C(0xbc00), UINT16_C(0xbf80)},
    /* minus one */
    {UINT64_C(0x4000000000000000), UINT16_C(0x4000), UINT16_C(0x4000)},
    /* two */
    {UINT64_C(0x3fe0000000000000), UINT16_C(0x3800), UINT16_C(0x3f00)},
    /* half */
    {UINT64_C(0x3ff0040000000000), UINT16_C(0x3c01), UINT16_C(0x3f80)},
    /* 1+2^-10: exact in f16 */
    {UINT64_C(0x3ff0020000000000), UINT16_C(0x3c00), UINT16_C(0x3f80)},
    /* 1+2^-11: f16 TIE, to even (down) */
    {UINT64_C(0x3ff0060000000000), UINT16_C(0x3c02), UINT16_C(0x3f80)},
    /* 1+3*2^-11: f16 TIE, to even (up) */
    {UINT64_C(0x3ff0100000000000), UINT16_C(0x3c04), UINT16_C(0x3f80)},
    /* 1+2^-8: bf16 TIE, to even (down) — TRUNCATION would give 0x3f80 too,
       so this row alone does not separate the two rules; the next one does */
    {UINT64_C(0x3ff0300000000000), UINT16_C(0x3c0c), UINT16_C(0x3f82)},
    /* 1+3*2^-8: bf16 TIE, to even (UP) — truncation gives 0x3f81 */
    {UINT64_C(0xbff0020000000000), UINT16_C(0xbc00), UINT16_C(0xbf80)},
    /* -(1+2^-11): f16 TIE, sign carried */
    {UINT64_C(0x40effc0000000000), UINT16_C(0x7bff), UINT16_C(0x4780)},
    /* f16 max finite, 65504 */
    {UINT64_C(0x40effde000000000), UINT16_C(0x7bff), UINT16_C(0x4780)},
    /* 65519: the largest double below the f16 overflow tie */
    {UINT64_C(0x40effe0000000000), UINT16_C(0x7c00), UINT16_C(0x4780)},
    /* 65520: f16 TIE at the top — rounds AWAY, to Inf */
    {UINT64_C(0x3f10000000000000), UINT16_C(0x0400), UINT16_C(0x3880)},
    /* f16 min normal, 2^-14 */
    {UINT64_C(0x3e70000000000000), UINT16_C(0x0001), UINT16_C(0x3380)},
    /* f16 min subnormal, 2^-24 */
    {UINT64_C(0x3e60000000000000), UINT16_C(0x0000), UINT16_C(0x3300)},
    /* 2^-25: f16 TIE, to even = +0 */
    {UINT64_C(0x3e78000000000000), UINT16_C(0x0002), UINT16_C(0x33c0)},
    /* 3*2^-25: f16 rounds up, to 2*2^-24 */
    {UINT64_C(0x3f0ff80000000000), UINT16_C(0x03ff), UINT16_C(0x3880)},
    /* f16 largest subnormal, 1023*2^-24 */
    {UINT64_C(0x3f0ffccccccccccd), UINT16_C(0x0400), UINT16_C(0x3880)},
    /* 1023.6*2^-24: an f16 subnormal that rounds up INTO the min normal */
    {UINT64_C(0x3810000000000000), UINT16_C(0x0000), UINT16_C(0x0080)},
    /* bf16 min normal, 2^-126 */
    {UINT64_C(0x37a0000000000000), UINT16_C(0x0000), UINT16_C(0x0001)},
    /* bf16 min subnormal, 2^-133 */
    {UINT64_C(0x3790000000000000), UINT16_C(0x0000), UINT16_C(0x0000)},
    /* 2^-134: bf16 TIE, to even = +0 */
    {UINT64_C(0x400921fb54442d18), UINT16_C(0x4248), UINT16_C(0x4049)},
    /* pi */
    {UINT64_C(0x3fb999999999999a), UINT16_C(0x2e66), UINT16_C(0x3dcd)},
    /* 0.1 */
    {UINT64_C(0xbfb999999999999a), UINT16_C(0xae66), UINT16_C(0xbdcd)},
    /* -0.1 */
    {UINT64_C(0x4197d78400000000), UINT16_C(0x7c00), UINT16_C(0x4cbf)},
    /* 1e8 */
    {UINT64_C(0xbe45798ee2308c3a), UINT16_C(0x8000), UINT16_C(0xb22c)},
    /* -1e-8: underflows f16 to NEGATIVE zero */
    {UINT64_C(0x47d2ced32a16a1b1), UINT16_C(0x7c00), UINT16_C(0x7e96)},
    /* 1e38: finite in bf16, Inf in f16 */
    {UINT64_C(0x7e37e43c8800759c), UINT16_C(0x7c00), UINT16_C(0x7f80)},
    /* 1e300: Inf in both */
    {UINT64_C(0x36a0000000000000), UINT16_C(0x0000), UINT16_C(0x0000)},
    /* 2^-149, the f32 min subnormal: zero in both */
    {UINT64_C(0x3ff0000010000000), UINT16_C(0x3c00), UINT16_C(0x3f80)},
    /* 1+2^-24: rounds back to 1 in both */
    {UINT64_C(0x47efe00000000000), UINT16_C(0x7c00), UINT16_C(0x7f7f)},
    /* bf16 max finite, (2-2^-7)*2^127 — Inf in f16 */
};

void
test_dtype_narrowing_vectors(void)
{
    size_t i;
    for (i = 0; i < sizeof g_f_vectors / sizeof g_f_vectors[0]; i++) {
        const dtype_vector_t *v = &g_f_vectors[i];
        double d = d_of(v->f64);
        TEST_ASSERT_EQUAL_HEX16(v->f16, velo_dtype_f16_from_f64(d));
        TEST_ASSERT_EQUAL_HEX16(v->bf16, velo_dtype_bf16_from_f64(d));
    }
}

void
test_dtype_bf16_is_not_a_truncation(void)
{
    /* THE ROW THAT SEPARATES THE TWO RULES, called out on its own because the
     * shortcut it rejects is the common one: bf16 narrowing is often written
     * as "keep the top 16 bits of the f32". That function is different, and it
     * is biased toward zero. 1 + 3*2^-8 sits exactly halfway between 0x3f81
     * and 0x3f82; truncation answers 0x3f81, ties-to-even answers 0x3f82. */
    double d = d_of(UINT64_C(0x3ff0300000000000));
    uint32_t as_f32 = velo_dtype_f32_from_f64(d);
    TEST_ASSERT_EQUAL_HEX32(0x3f818000, as_f32); /* exact in binary32 */
    TEST_ASSERT_EQUAL_HEX16(0x3f81, (uint16_t)(as_f32 >> 16)); /* truncation */
    TEST_ASSERT_EQUAL_HEX16(0x3f82, velo_dtype_bf16_from_f64(d));
}

/* --------------------------------------------------------------------- */
/* (1) Widening, NaN, Inf, signed zero.                                  */
/* --------------------------------------------------------------------- */

void
test_dtype_widening_is_exact(void)
{
    /* Every finite vector above widens back to a double that narrows to the
     * SAME encoding — the widening is exact, so a re-narrow is the identity.
     * (The vectors' own doubles do not generally survive a round trip; the
     * ENCODINGS do, which is the property storage depends on.) */
    size_t i;
    for (i = 0; i < sizeof g_f_vectors / sizeof g_f_vectors[0]; i++) {
        const dtype_vector_t *v = &g_f_vectors[i];
        TEST_ASSERT_EQUAL_HEX16(
            v->f16, velo_dtype_f16_from_f64(velo_dtype_f16_to_f64(v->f16)));
        TEST_ASSERT_EQUAL_HEX16(
            v->bf16, velo_dtype_bf16_from_f64(velo_dtype_bf16_to_f64(v->bf16)));
    }

    /* Absolute values, so "exact" is pinned and not merely self-consistent. */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x3ff0000000000000),
                            b_of(velo_dtype_f16_to_f64(0x3c00))); /* 1.0 */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x3e70000000000000),
                            b_of(velo_dtype_f16_to_f64(0x0001))); /* 2^-24 */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x3f10000000000000),
                            b_of(velo_dtype_f16_to_f64(0x0400))); /* 2^-14 */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x40effc0000000000),
                            b_of(velo_dtype_f16_to_f64(0x7bff))); /* 65504 */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x37a0000000000000),
                            b_of(velo_dtype_bf16_to_f64(0x0001))); /* 2^-133 */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x3810000000000000),
                            b_of(velo_dtype_bf16_to_f64(0x0080))); /* 2^-126 */
}

void
test_dtype_signed_zero(void)
{
    /* Signed zero survives in BOTH directions and through the element
     * accessors — the sign of a zero is the one bit a "value is 0, write 0"
     * shortcut silently drops. */
    TEST_ASSERT_EQUAL_HEX16(0x8000, velo_dtype_f16_from_f64(-0.0));
    TEST_ASSERT_EQUAL_HEX16(0x0000, velo_dtype_f16_from_f64(0.0));
    TEST_ASSERT_EQUAL_HEX16(0x8000, velo_dtype_bf16_from_f64(-0.0));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x8000000000000000),
                            b_of(velo_dtype_f16_to_f64(0x8000)));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x8000000000000000),
                            b_of(velo_dtype_bf16_to_f64(0x8000)));

    {
        unsigned char buf[8];
        velo_dtype_store_f64(buf, VELO_DTYPE_F16, 0, -0.0);
        TEST_ASSERT_EQUAL_HEX64(
            UINT64_C(0x8000000000000000),
            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_F16, 0)));
        velo_dtype_store_f64(buf, VELO_DTYPE_F32, 0, -0.0);
        TEST_ASSERT_EQUAL_HEX64(
            UINT64_C(0x8000000000000000),
            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_F32, 0)));
    }
}

void
test_dtype_infinity(void)
{
    double inf = d_of(UINT64_C(0x7ff0000000000000));
    double ninf = d_of(UINT64_C(0xfff0000000000000));

    TEST_ASSERT_EQUAL_HEX16(0x7c00, velo_dtype_f16_from_f64(inf));
    TEST_ASSERT_EQUAL_HEX16(0xfc00, velo_dtype_f16_from_f64(ninf));
    TEST_ASSERT_EQUAL_HEX16(0x7f80, velo_dtype_bf16_from_f64(inf));
    TEST_ASSERT_EQUAL_HEX16(0xff80, velo_dtype_bf16_from_f64(ninf));

    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x7ff0000000000000),
                            b_of(velo_dtype_f16_to_f64(0x7c00)));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0xfff0000000000000),
                            b_of(velo_dtype_bf16_to_f64(0xff80)));
}

void
test_dtype_nan_payloads(void)
{
    /* NARROWING keeps the top payload bits, forces QUIET, and can never turn
     * a NaN into an Inf. The last is the one that bites: a payload living
     * entirely in the low bits shifts out to zero, and zero payload with the
     * all-ones exponent spells infinity. */
    TEST_ASSERT_EQUAL_HEX16(
        0x7e00, velo_dtype_f16_from_f64(d_of(UINT64_C(0x7ff8000000000000))));
    TEST_ASSERT_EQUAL_HEX16(
        0xfe00, velo_dtype_f16_from_f64(d_of(UINT64_C(0xfff8000000000000))));
    /* payload 0b1010… in the leading bits survives */
    TEST_ASSERT_EQUAL_HEX16(
        0x7e80, velo_dtype_f16_from_f64(d_of(UINT64_C(0x7ffa000000000000))));
    /* a SIGNALLING encoding is quieted (bit 51 clear on the way in) */
    TEST_ASSERT_EQUAL_HEX16(
        0x7f00, velo_dtype_f16_from_f64(d_of(UINT64_C(0x7ff4000000000000))));
    /* payload entirely in the low bits: shifts out, must NOT become Inf */
    TEST_ASSERT_EQUAL_HEX16(
        0x7e00, velo_dtype_f16_from_f64(d_of(UINT64_C(0x7ff0000000000001))));
    TEST_ASSERT_EQUAL_HEX16(
        0x7fc0, velo_dtype_bf16_from_f64(d_of(UINT64_C(0x7ff0000000000001))));

    /* WIDENING keeps the payload in the leading mantissa bits and quiets. */
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x7ff8000000000000),
                            b_of(velo_dtype_f16_to_f64(0x7e00)));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x7ffa000000000000),
                            b_of(velo_dtype_f16_to_f64(0x7e80)));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x7ff8040000000000),
                            b_of(velo_dtype_f16_to_f64(0x7c01)));
    TEST_ASSERT_EQUAL_HEX64(UINT64_C(0x7ff8000000000000),
                            b_of(velo_dtype_bf16_to_f64(0x7fc0)));
    TEST_ASSERT_TRUE(is_nan(velo_dtype_f16_to_f64(0x7c01)));
}

/* --------------------------------------------------------------------- */
/* (2) The exhaustive round trip.                                        */
/* --------------------------------------------------------------------- */

static void
roundtrip_all(unsigned exp_bits, unsigned mant_bits)
{
    uint32_t emax = (1u << exp_bits) - 1u;
    uint32_t mmask = (1u << mant_bits) - 1u;
    uint32_t quiet = 1u << (mant_bits - 1u);
    uint32_t b;

    for (b = 0; b <= 0xffffu; b++) {
        uint32_t got = velo_dtype_pack_binary(
            velo_dtype_unpack_binary(b, exp_bits, mant_bits), exp_bits,
            mant_bits);
        uint32_t want = b;
        if (((b >> mant_bits) & emax) == emax && (b & mmask) != 0) {
            want = b | quiet; /* a NaN comes back QUIET, payload intact */
        }
        if (got != want) {
            char msg[96];
            snprintf(msg, sizeof msg, "e%u m%u: %#06x -> %#06x, expected %#06x",
                     exp_bits, mant_bits, (unsigned)b, (unsigned)got,
                     (unsigned)want);
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

void
test_dtype_f16_roundtrip_exhaustive(void)
{
    /* All 65536 encodings. Hand-written vectors cannot cover the subnormal
     * normalisation loop or the 2048-encoding NaN space; this does, and it
     * costs microseconds. */
    roundtrip_all(5, 10);
}

void
test_dtype_bf16_roundtrip_exhaustive(void)
{
    roundtrip_all(8, 7);
}

/* --------------------------------------------------------------------- */
/* (3) The F32 differential against the compiler's own conversion.       */
/* --------------------------------------------------------------------- */

#define DTYPE_CORPUS 2048

/* Boundaries first (where a shift cascade goes wrong), then a deterministic
 * pseudo-random tail — SplitMix64, deterministic because a failing sweep must
 * be reproducible.
 *
 * THE TAIL'S EXPONENT IS BIASED, and the reason is measured. Reading raw
 * random 64-bit patterns as doubles spreads the exponent field uniformly over
 * [0, 2047], of which only 254 values are in binary32's range at all: an
 * earlier version of this corpus put 876 of its 2048 entries in overflow, 862
 * in underflow, and left just 23 in the f32 SUBNORMAL region — the region where
 * the software kernel is most fragile. The bias below lands the tail across the
 * subnormal / normal / overflow boundary instead, where the differential can
 * see something. The NaN patterns are listed explicitly for the same reason:
 * uniform random draws produced ZERO of them, so the sweep's NaN arm had never
 * executed. */
static uint64_t
corpus_at(unsigned i)
{
    static const uint64_t fixed[] = {
        UINT64_C(0x0000000000000000), /* +0 */
        UINT64_C(0x8000000000000000), /* -0 */
        UINT64_C(0x3ff0000000000000), /* 1 */
        UINT64_C(0xbff0000000000000), /* -1 */
        UINT64_C(0x7ff0000000000000), /* +Inf */
        UINT64_C(0xfff0000000000000), /* -Inf */
        UINT64_C(0x0000000000000001), /* min f64 subnormal */
        UINT64_C(0x7fefffffffffffff), /* max f64 finite */
        UINT64_C(0x36a0000000000000), /* 2^-149, min f32 subnormal */
        UINT64_C(0x3690000000000000), /* 2^-150: f32 TIE to even = 0 */
        UINT64_C(0x36b0000000000000), /* 3*2^-150 */
        UINT64_C(0x3810000000000000), /* 2^-126, min f32 normal */
        UINT64_C(0x47efffffe0000000), /* max f32 finite */
        UINT64_C(0x47effffff0000000), /* f32 overflow TIE -> Inf */
        UINT64_C(0x47efffffefffffff), /* just below it -> max finite */
        UINT64_C(0x3ff0000010000000), /* 1+2^-24: f32 TIE, to even (down) */
        UINT64_C(0x3ff0000030000000), /* 1+3*2^-24: f32 TIE, to even (up) */
        UINT64_C(0x3ff0000020000000), /* 1+2^-23: exact in f32 */
        UINT64_C(0x400921fb54442d18), /* pi */
        UINT64_C(0x3fb999999999999a), /* 0.1 */
        UINT64_C(0x7ff8000000000000), /* quiet NaN */
        UINT64_C(0xfff4000000000000), /* negative SIGNALLING NaN */
        UINT64_C(0x7ff0000000000001), /* NaN whose payload is all low bits */
    };
    uint64_t x;
    uint64_t e;
    if (i < sizeof fixed / sizeof fixed[0]) {
        return fixed[i];
    }
    x = (uint64_t)(i + 1) * UINT64_C(0x9e3779b97f4a7c15);
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    x ^= x >> 31;
    /* Keep the sign and the 52-bit mantissa; replace the exponent with one
     * drawn from [860, 1163] — binary32's normal range is [897, 1150], so the
     * window straddles both ends and covers the subnormal shelf below it. */
    e = 860u + (x % 304u);
    return (x & UINT64_C(0x800fffffffffffff)) | (e << 52);
}

void
test_dtype_f32_differential(void)
{
    unsigned i;
    for (i = 0; i < DTYPE_CORPUS; i++) {
        uint64_t bits = corpus_at(i);
        double d = d_of(bits);
        uint32_t hw = velo_dtype_f32_from_f64(d);
        uint32_t sw = velo_dtype_sw_f32_from_f64(d);
        double hw_back;
        double sw_back;

        if (is_nan(d)) {
            /* A NaN's PAYLOAD after a hardware conversion is not specified by
             * the C standard, so the sweep asserts only what is: it is still a
             * NaN, with the sign carried. The payload rule of the software arm
             * is pinned absolutely in test_dtype_nan_payloads, and
             * exhaustively for F16/BF16 in the round-trip tests. */
            TEST_ASSERT_TRUE((hw & 0x7fffffffu) > 0x7f800000u);
            TEST_ASSERT_TRUE((sw & 0x7fffffffu) > 0x7f800000u);
            TEST_ASSERT_EQUAL_HEX32(hw >> 31, sw >> 31);
        } else if (hw != sw) {
            char msg[96];
            snprintf(msg, sizeof msg, "f64 %#018llx -> hw %#010x, sw %#010x",
                     (unsigned long long)bits, (unsigned)hw, (unsigned)sw);
            TEST_FAIL_MESSAGE(msg);
        }

        /* ...and the widening direction, over the same 32-bit patterns. */
        hw_back = velo_dtype_f32_to_f64((uint32_t)(bits >> 32));
        sw_back = velo_dtype_sw_f32_to_f64((uint32_t)(bits >> 32));
        if (is_nan(hw_back)) {
            TEST_ASSERT_TRUE(is_nan(sw_back));
        } else {
            TEST_ASSERT_EQUAL_HEX64(b_of(hw_back), b_of(sw_back));
        }
    }
}

/* --------------------------------------------------------------------- */
/* (4) Integer narrowing, element access, totality.                      */
/* --------------------------------------------------------------------- */

void
test_dtype_int_narrowing_wraps(void)
{
    /* WRAPPING two's complement, not saturation and not a fault — the same
     * call int_ops.h makes for velo's `int` arithmetic. A range policy is the
     * CALLER's (T3's write path); this layer is total and silent. */
    unsigned char buf[8];

    velo_dtype_store_i64(buf, VELO_DTYPE_I8, 0, 127);
    TEST_ASSERT_EQUAL_INT64(127, velo_dtype_load_i64(buf, VELO_DTYPE_I8, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I8, 0, 128); /* INT8_MAX + 1 */
    TEST_ASSERT_EQUAL_INT64(-128, velo_dtype_load_i64(buf, VELO_DTYPE_I8, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I8, 0, -129); /* INT8_MIN - 1 */
    TEST_ASSERT_EQUAL_INT64(127, velo_dtype_load_i64(buf, VELO_DTYPE_I8, 0));

    velo_dtype_store_i64(buf, VELO_DTYPE_U8, 0, 255);
    TEST_ASSERT_EQUAL_INT64(255, velo_dtype_load_i64(buf, VELO_DTYPE_U8, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_U8, 0, 256); /* UINT8_MAX + 1 */
    TEST_ASSERT_EQUAL_INT64(0, velo_dtype_load_i64(buf, VELO_DTYPE_U8, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_U8, 0, -1);
    TEST_ASSERT_EQUAL_INT64(255, velo_dtype_load_i64(buf, VELO_DTYPE_U8, 0));

    velo_dtype_store_i64(buf, VELO_DTYPE_I16, 0, 32767);
    TEST_ASSERT_EQUAL_INT64(32767, velo_dtype_load_i64(buf, VELO_DTYPE_I16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I16, 0, 32768);
    TEST_ASSERT_EQUAL_INT64(-32768,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I16, 0, -32769);
    TEST_ASSERT_EQUAL_INT64(32767, velo_dtype_load_i64(buf, VELO_DTYPE_I16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I16, 0, 65536); /* a whole period */
    TEST_ASSERT_EQUAL_INT64(0, velo_dtype_load_i64(buf, VELO_DTYPE_I16, 0));

    /* U16 zero-extends: 40000 reads back 40000 where I16 reads -25536. */
    velo_dtype_store_i64(buf, VELO_DTYPE_U16, 0, 40000);
    TEST_ASSERT_EQUAL_INT64(40000, velo_dtype_load_i64(buf, VELO_DTYPE_U16, 0));
    TEST_ASSERT_EQUAL_INT64(-25536,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_U16, 0, 65535);
    TEST_ASSERT_EQUAL_INT64(65535, velo_dtype_load_i64(buf, VELO_DTYPE_U16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_U16, 0, 65536); /* UINT16_MAX + 1 */
    TEST_ASSERT_EQUAL_INT64(0, velo_dtype_load_i64(buf, VELO_DTYPE_U16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_U16, 0, -1);
    TEST_ASSERT_EQUAL_INT64(65535, velo_dtype_load_i64(buf, VELO_DTYPE_U16, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_U16, 0, 70000);
    TEST_ASSERT_EQUAL_INT64(4464, velo_dtype_load_i64(buf, VELO_DTYPE_U16, 0));
    TEST_ASSERT_EQUAL_INT64(4464, velo_dtype_wrap_i64(VELO_DTYPE_U16, 70000));
    TEST_ASSERT_EQUAL_INT64(65535, velo_dtype_wrap_i64(VELO_DTYPE_U16, -1));

    velo_dtype_store_i64(buf, VELO_DTYPE_I32, 0, INT32_MAX);
    TEST_ASSERT_EQUAL_INT64(INT32_MAX,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I32, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I32, 0, (int64_t)INT32_MAX + 1);
    TEST_ASSERT_EQUAL_INT64(INT32_MIN,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I32, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I32, 0, (int64_t)INT32_MIN - 1);
    TEST_ASSERT_EQUAL_INT64(INT32_MAX,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I32, 0));

    velo_dtype_store_i64(buf, VELO_DTYPE_I64, 0, INT64_MIN);
    TEST_ASSERT_EQUAL_INT64(INT64_MIN,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I64, 0));
    velo_dtype_store_i64(buf, VELO_DTYPE_I64, 0, INT64_MAX);
    TEST_ASSERT_EQUAL_INT64(INT64_MAX,
                            velo_dtype_load_i64(buf, VELO_DTYPE_I64, 0));
}

void
test_dtype_index_is_in_elements(void)
{
    /* The index is an ELEMENT index. A byte index would still "work" for I8
     * and U8, which is exactly why the check has to use a wider format and
     * inspect the raw bytes rather than only reading back what it wrote. */
    unsigned char buf[16];
    unsigned char expect[16];
    uint16_t h;
    int i;

    memset(buf, 0xcd, sizeof buf);
    for (i = 0; i < 4; i++) {
        velo_dtype_store_i64(buf, VELO_DTYPE_I32, (size_t)i, 0x01020300 + i);
    }
    for (i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_INT64(
            0x01020300 + i,
            velo_dtype_load_i64(buf, VELO_DTYPE_I32, (size_t)i));
    }
    /* ...and nothing past the fourth element was touched. */
    memset(buf, 0xcd, sizeof buf);
    memset(expect, 0xcd, sizeof expect);
    velo_dtype_store_i64(buf, VELO_DTYPE_I32, 2, 0);
    memset(expect + 8, 0x00, 4);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expect, buf, sizeof buf);

    /* An F16 element at index 3 occupies bytes 6..7 — and NOTHING else. The
     * fill is 0xcd, not 0, so "untouched" is distinguishable from "written
     * zero"; a 0-fill would let a store that cleared its neighbours pass. */
    memset(buf, 0xcd, sizeof buf);
    velo_dtype_store_f64(buf, VELO_DTYPE_F16, 3, 1.0);
    memcpy(&h, buf + 6, sizeof h);
    TEST_ASSERT_EQUAL_HEX16(0x3c00, h);
    TEST_ASSERT_EQUAL_HEX8(0xcd, buf[5]);
    TEST_ASSERT_EQUAL_HEX8(0xcd, buf[8]);

    /* Every float format round-trips a value it can represent exactly, at a
     * nonzero index. */
    memset(buf, 0, sizeof buf);
    velo_dtype_store_f64(buf, VELO_DTYPE_F64, 1, -2.5);
    TEST_ASSERT_EQUAL_HEX64(b_of(-2.5),
                            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_F64, 1)));
    velo_dtype_store_f64(buf, VELO_DTYPE_F32, 2, -2.5);
    TEST_ASSERT_EQUAL_HEX64(b_of(-2.5),
                            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_F32, 2)));
    velo_dtype_store_f64(buf, VELO_DTYPE_BF16, 5, -2.5);
    TEST_ASSERT_EQUAL_HEX64(b_of(-2.5),
                            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_BF16, 5)));
}

void
test_dtype_accessors_are_total(void)
{
    /* TOTAL, per the header's contract: a mismatched accessor family and an
     * invalid id have a defined answer rather than undefined behaviour. The
     * checker is what pairs an accessor with a dtype and cannot produce a
     * mismatched pair — but a rule that holds only because nothing violates it
     * is a precondition, and this header does not have any. */
    unsigned char buf[16];
    unsigned char expect[16];

    memset(buf, 0x5a, sizeof buf);
    memcpy(expect, buf, sizeof expect);

    TEST_ASSERT_EQUAL_INT64(0, velo_dtype_load_i64(buf, VELO_DTYPE_F32, 0));
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_dtype_load_i64(buf, VELO_DTYPE_RESERVED_5, 0));
    TEST_ASSERT_EQUAL_HEX64(0,
                            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_I32, 0)));
    TEST_ASSERT_EQUAL_HEX64(
        0, b_of(velo_dtype_load_f64(buf, VELO_DTYPE_RESERVED_14, 0)));
    TEST_ASSERT_EQUAL_HEX64(0,
                            b_of(velo_dtype_load_f64(buf, VELO_DTYPE_U16, 0)));

    velo_dtype_store_i64(buf, VELO_DTYPE_F32, 0, 1);
    velo_dtype_store_i64(buf, VELO_DTYPE_RESERVED_5, 0, 1);
    velo_dtype_store_f64(buf, VELO_DTYPE_I32, 0, 1.0);
    velo_dtype_store_f64(buf, VELO_DTYPE_LIMIT, 0, 1.0);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expect, buf, sizeof buf);
}

/* THE BLOCK LAYOUT (gitea #49 T3): velo_array_bytes is the ONE length rule
 * three readers share — the checker for a fixed length, the VM's
 * velo_lang_array_new and the emitted C's velo_cgarray_new for a dynamic one —
 * so a length legal on one side cannot fault on another. Its 0 answer is the
 * single "not a legal block" spelling, and every caller tests exactly that. */
static void
test_dtype_array_bytes(void)
{
    TEST_ASSERT_EQUAL_UINT64(8, velo_array_bytes(VELO_DTYPE_F64, 1));
    TEST_ASSERT_EQUAL_UINT64(32, velo_array_bytes(VELO_DTYPE_F32, 8));
    /* An ODD count of 2-byte elements: the size is in ELEMENTS, so this is 14
     * and not a rounded-up multiple of anything. */
    TEST_ASSERT_EQUAL_UINT64(14, velo_array_bytes(VELO_DTYPE_F16, 7));
    TEST_ASSERT_EQUAL_UINT64(3, velo_array_bytes(VELO_DTYPE_U8, 3));
    TEST_ASSERT_EQUAL_UINT64(6, velo_array_bytes(VELO_DTYPE_U16, 3));
    TEST_ASSERT_EQUAL_UINT64(
        2 * (uint64_t)VELO_ARRAY_MAX_LEN,
        velo_array_bytes(VELO_DTYPE_BF16, VELO_ARRAY_MAX_LEN));

    /* An EMPTY block is legal (gitea #1844) and still occupies one element,
     * so its base is a real pointer; the total shape rule says -1, not 0,
     * for an illegal shape and 0 for an empty one. */
    TEST_ASSERT_EQUAL_UINT64(4, velo_array_bytes(VELO_DTYPE_F32, 0));
    {
        const int64_t empty[2] = {3, 0};
        const int64_t bad[2] = {3, -1};
        TEST_ASSERT_EQUAL_INT64(0, velo_tensor_elems(empty, 2));
        TEST_ASSERT_EQUAL_INT64(-1, velo_tensor_elems(bad, 2));
        TEST_ASSERT_EQUAL_INT64(-1, velo_tensor_elems(empty, 0));
    }
    /* The refusals. */
    TEST_ASSERT_EQUAL_UINT64(0, velo_array_bytes(VELO_DTYPE_F32, -1));
    TEST_ASSERT_EQUAL_UINT64(
        0, velo_array_bytes(VELO_DTYPE_F32, VELO_ARRAY_MAX_LEN + 1));
    TEST_ASSERT_EQUAL_UINT64(0, velo_array_bytes(VELO_DTYPE_F32, INT64_MAX));
    /* A reserved id has no width, so it names no block — the same total "0"
     * every other accessor in this header answers with. */
    TEST_ASSERT_EQUAL_UINT64(0, velo_array_bytes(VELO_DTYPE_RESERVED_5, 4));
    TEST_ASSERT_EQUAL_UINT64(0, velo_array_bytes(VELO_DTYPE_LIMIT, 4));

    /* The alignment is a power of two — velo_arena_alloc_aligned's documented
     * precondition, and the VM's manual carve masks with (ALIGN - 1). */
    TEST_ASSERT_NOT_EQUAL_UINT32(0, VELO_ARRAY_ALIGN);
    TEST_ASSERT_EQUAL_UINT32(0, VELO_ARRAY_ALIGN & (VELO_ARRAY_ALIGN - 1u));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_dtype_table);
    RUN_TEST(test_dtype_reserved_ids_are_not_dtypes);
    RUN_TEST(test_dtype_from_name);
    RUN_TEST(test_dtype_compute_kind);
    RUN_TEST(test_dtype_narrowing_vectors);
    RUN_TEST(test_dtype_bf16_is_not_a_truncation);
    RUN_TEST(test_dtype_widening_is_exact);
    RUN_TEST(test_dtype_signed_zero);
    RUN_TEST(test_dtype_infinity);
    RUN_TEST(test_dtype_nan_payloads);
    RUN_TEST(test_dtype_f16_roundtrip_exhaustive);
    RUN_TEST(test_dtype_bf16_roundtrip_exhaustive);
    RUN_TEST(test_dtype_f32_differential);
    RUN_TEST(test_dtype_int_narrowing_wraps);
    RUN_TEST(test_dtype_index_is_in_elements);
    RUN_TEST(test_dtype_accessors_are_total);
    RUN_TEST(test_dtype_array_bytes);
    return UNITY_END();
}
