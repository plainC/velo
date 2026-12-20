/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file formatlang.c
 * @brief `format(value, spec)`'s v1 mini-language core (see formatlang.h).
 */

#include "velo/lang/formatlang.h"

#include <math.h> /* isnan/isinf (velo_lang_float_shortest_repr) */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h> /* strtod/strtol (velo_lang_float_shortest_repr) */
#include <string.h>

#include "velo/lang/float_ops.h" /* velo_lang_fround_nd */

/* The parsed spec, before it is checked against the value's kind. `type == 0`
 * means no type char was written (the render picks a default per @ref
 * velo_fmt_kind_t). `align == 0` likewise defers to a per-kind default
 * (numbers right, strings left) — the same default Python uses. */
typedef struct {
    char fill;
    char align; /* '<', '>', '^', '=' (only from the `0` shortcut), or 0 */
    long width; /* 0 if absent */
    long prec;  /* -1 if absent */
    char type;  /* 'f', 'd', 's', or 0 */
    bool alt;   /* '#': the 0x / 0o / 0b prefix of an int-radix type */
} fmt_spec_t;

static void
set_err(char *errmsg, size_t errmsg_cap, const char *msg)
{
    if (errmsg != NULL && errmsg_cap > 0) {
        snprintf(errmsg, errmsg_cap, "%s", msg);
    }
}

/* @ref set_err for a message that names the offending type letter (e.g. "type
 * 'x' requires an int value") — @p fmt takes exactly one %c. */
static void
set_err_c(char *errmsg, size_t errmsg_cap, const char *fmt, char c)
{
    if (errmsg != NULL && errmsg_cap > 0) {
        snprintf(errmsg, errmsg_cap, fmt, c);
    }
}

static bool
is_align_char(char c)
{
    return c == '<' || c == '>' || c == '^';
}

/* Parse the v1 (+ slice 2) grammar: [fill]align / 0 / width / .prec / type.
 *
 * The `0` zero-pad shortcut is Python's SIGN-AWARE zero padding (replacing
 * DEC-64-2's plain `0>` fill): fill `0` with the `=` alignment, which pads
 * BETWEEN a number's sign and its digits, so `format(-5, "05d")` renders
 * "-0005". `=` has no letter in this grammar yet (the spec's `sign` field may
 * expose it); the shortcut is its only
 * source. On a str there is no sign, so the render treats `=` as
 * `>` there (the shortcut's old meaning, kept). Combining the shortcut with
 * an EXPLICIT `[fill]align` is rejected rather than silently letting one win
 * over the other. */
static bool
parse_spec(const char *spec, size_t spec_len, fmt_spec_t *out, char *errmsg,
           size_t errmsg_cap)
{
    const char *p = spec;
    const char *end = spec + spec_len;
    out->fill = ' ';
    out->align = '\0';
    out->width = 0;
    out->prec = -1;
    out->type = '\0';
    out->alt = false;

    if (end - p >= 2 && is_align_char(p[1])) {
        out->fill = p[0];
        out->align = p[1];
        p += 2;
    } else if (end - p >= 1 && is_align_char(p[0])) {
        out->align = p[0];
        p += 1;
    }
    if (p < end && *p == '#') {
        out->alt = true;
        p++;
    }
    if (p < end && *p == '0') {
        if (out->align != '\0') {
            set_err(errmsg, errmsg_cap,
                    "format(): the '0' zero-pad flag cannot combine with an "
                    "explicit alignment");
            return false;
        }
        out->fill = '0';
        out->align = '=';
        p++;
    }
    while (p < end && *p >= '0' && *p <= '9') {
        out->width = out->width * 10 + (*p - '0');
        if (out->width > VELO_LANG_FORMAT_MAX) {
            set_err(errmsg, errmsg_cap, "format(): width is too large");
            return false;
        }
        p++;
    }
    if (p < end && *p == '.') {
        p++;
        bool any_digit = false;
        out->prec = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            any_digit = true;
            out->prec = out->prec * 10 + (*p - '0');
            if (out->prec > VELO_LANG_FORMAT_MAX) {
                set_err(errmsg, errmsg_cap, "format(): precision is too large");
                return false;
            }
            p++;
        }
        if (!any_digit) {
            set_err(errmsg, errmsg_cap,
                    "format(): expected digits after '.' in the spec");
            return false;
        }
    }
    if (p < end) {
        out->type = *p;
        p++;
    }
    if (p != end) {
        set_err(errmsg, errmsg_cap,
                "format(): unrecognized characters in the spec");
        return false;
    }
    if (out->type != '\0' && out->type != 'f' && out->type != 'e' &&
        out->type != 'g' && out->type != 'd' && out->type != 'x' &&
        out->type != 'X' && out->type != 'o' && out->type != 'b' &&
        out->type != 's') {
        set_err(errmsg, errmsg_cap, "format(): unrecognized type in the spec");
        return false;
    }
    if (out->alt && out->type != 'x' && out->type != 'X' && out->type != 'o' &&
        out->type != 'b') {
        set_err(errmsg, errmsg_cap,
                "format(): the '#' flag needs type 'x', 'X', 'o' or 'b'");
        return false;
    }
    return true;
}

/* Render @p mag (an UNSIGNED magnitude) in @p base (2, 8, or 16) into @p buf
 * (@p buf_cap bytes), NUL-terminated. Base 16 (`X`/`x`) and 8 (`o`) go through
 * snprintf; base 2 (`b`) has no printf conversion, so it is built by hand,
 * most-significant bit first. Returns the digit count on success, -1 if
 * @p buf_cap is too small (unreachable for `mag`'s 64-bit range against the
 * caller's buffer, but checked rather than assumed). */
static int
render_uint_radix(char *buf, size_t buf_cap, uint64_t mag, int base, bool upper)
{
    if (base == 16) {
        int n = snprintf(buf, buf_cap, upper ? "%llX" : "%llx",
                         (unsigned long long)mag);
        return (n < 0 || (size_t)n >= buf_cap) ? -1 : n;
    }
    if (base == 8) {
        int n = snprintf(buf, buf_cap, "%llo", (unsigned long long)mag);
        return (n < 0 || (size_t)n >= buf_cap) ? -1 : n;
    }
    /* base 2: no printf conversion exists, so build it MSB-first by hand. */
    if (mag == 0) {
        if (buf_cap < 2) {
            return -1;
        }
        buf[0] = '0';
        buf[1] = '\0';
        return 1;
    }
    char tmp[64]; /* 64 bits, no sign: never more than 64 binary digits */
    int n = 0;
    uint64_t v = mag;
    while (v > 0) {
        tmp[n++] = (char)('0' + (v & 1));
        v >>= 1;
    }
    if ((size_t)n >= buf_cap) {
        return -1;
    }
    for (int k = 0; k < n; k++) {
        buf[k] = tmp[n - 1 - k];
    }
    buf[n] = '\0';
    return n;
}

/* The ONE spelling of a non-finite double (DEC-533-9 (a)): `nan` (a NaN's
 * sign bit and payload are dropped, as Python does), `inf`, `-inf` -- on
 * every platform, where printf's own spelling varies (`-nan` on glibc,
 * `-nan(ind)` on MSVC's CRT). NULL for a finite @p v. Every float render
 * here (the shortest repr and each `format()` float path) asks this first. */
static const char *
nonfinite_spelling(double v)
{
    if (isnan(v)) {
        return "nan";
    }
    if (isinf(v)) {
        return v < 0 ? "-inf" : "inf";
    }
    return NULL;
}

/* Copy @p word into @p buf (@p bufsz bytes) NUL-terminated; its length, or
 * -1 when it does not fit. */
static long
copy_word(char *buf, size_t bufsz, const char *word)
{
    int n = snprintf(buf, bufsz, "%s", word);
    return (n < 0 || (size_t)n >= bufsz) ? -1 : (long)n;
}

/* Try rendering @p v with @p prec significant digits through `%.*e`
 * (ALWAYS scientific, so a caller sweeping precisions cannot hit `%.*g`'s
 * own fixed/scientific auto-switch — see velo_lang_float_shortest_repr's
 * doc for why that coupling is a bug here). On a round-trip match, fills
 * @p exp10_out with the found exponent and returns true. */
static bool
try_precision(double v, int prec, int *exp10_out)
{
    char tmp[48];
    int n = snprintf(tmp, sizeof tmp, "%.*e", prec - 1, v);
    if (n < 0 || (size_t)n >= sizeof tmp) {
        return false;
    }
    if (strtod(tmp, NULL) != v) {
        return false;
    }
    const char *epos = strchr(tmp, 'e');
    *exp10_out = epos != NULL ? (int)strtol(epos + 1, NULL, 10) : 0;
    return true;
}

long
velo_lang_float_shortest_repr(char *buf, size_t bufsz, double v)
{
    const char *word = nonfinite_spelling(v);
    if (word != NULL) {
        return copy_word(buf, bufsz, word);
    }
    if (v == 0.0) {
        /* +0.0/-0.0 are a degenerate case for the digit-count search below
         * (there is no "first significant digit" of zero) — %.0f already
         * spells this correctly ("0"/"-0"), unchanged by this fix. */
        int n = snprintf(buf, bufsz, "%.0f", v);
        return (n < 0 || (size_t)n >= bufsz) ? -1 : (long)n;
    }
    /* Find the SHORTEST significant-digit count P (1..17; ISO C's
     * DBL_DECIMAL_DIG guarantees 17 always round-trips a finite double).
     *
     * FAST PATH FIRST (measured: a naive ascending 1..17 scan is ~24x
     * slower than plain %g over a 1e6-iteration print(float) loop —
     * 0.07s -> 1.68s — because almost every double that comes out of REAL
     * arithmetic needs 15-17 significant digits, so the naive scan wastes
     * 14-16 failed trials before succeeding near the top every time).
     * Exploits round-trip MONOTONICITY: if precision Q round-trips, so
     * does any Q' > Q (more digits only refine the decimal value TOWARD
     * v, never away from it), so its contrapositive holds too — if
     * precision Q+1 does NOT round-trip, neither does any precision <= Q.
     * Concretely: try 15; if it round-trips, minimal P could still be
     * smaller, so fall through to the ordinary 1..14 scan below (this is
     * the rare case — most real doubles need more than 15 digits — so the
     * fast path costs exactly one extra trial here, never more). If 15
     * FAILS, by the contrapositive above 1..14 are GUARANTEED to fail too,
     * so they are skipped entirely and only 16 (then, if that also fails,
     * 17 — always successful) is tried. This is provably exact — it
     * changes NOTHING about which P is found or what gets rendered, only
     * how many trials it costs to find it. */
    int p;
    int exp10 = 0;
    if (try_precision(v, 15, &exp10)) {
        p = 15;
        for (int trial = 1; trial <= 14; trial++) {
            int e;
            if (try_precision(v, trial, &e)) {
                p = trial;
                exp10 = e;
                break;
            }
        }
    } else if (try_precision(v, 16, &exp10)) {
        p = 16;
    } else {
        p = 17;
        /* Unreachable failure: DBL_DECIMAL_DIG guarantees 17 always
         * round-trips a finite double. exp10 would keep its stale value
         * (0, from the two failed trials above) if this somehow did fail —
         * defensive only, never observed. */
        (void)try_precision(v, 17, &exp10);
    }
    /* decpt is the digit string's own decimal-point position (v =
     * 0.d1d2…dP x 10^decpt) — CPython's OWN repr()/str() threshold
     * (`Python/pystrtod.c`'s format code 'r': scientific iff decpt <= -4 or
     * decpt > 16), reproduced here because it is exactly the rule that
     * separates "10.0" (decpt=2, fixed) from "1e+16" (decpt=17, scientific)
     * even though BOTH have the shortest possible P=1 — the property
     * `%.*g`'s precision-coupled rule cannot express. */
    int decpt = exp10 + 1;
    if (decpt > -4 && decpt <= 16) {
        int frac = p - decpt;
        if (frac < 0) {
            frac = 0;
        }
        int n = snprintf(buf, bufsz, "%.*f", frac, v);
        if (n > 0 && (size_t)n < bufsz && strtod(buf, NULL) == v) {
            return (long)n;
        }
        /* Not observed, not assumed: fixed notation's OWN correctly-rounded
         * digits should equal the %e search's, but this re-verifies rather
         * than trust it, and falls through to the scientific render below
         * (which the search already proved round-trips) instead of
         * returning a string that might not. */
    }
    int n = snprintf(buf, bufsz, "%.*e", p - 1, v);
    return (n < 0 || (size_t)n >= bufsz) ? -1 : (long)n;
}

double
velo_lang_fround_nd(double x, int64_t nd)
{
    if (!isfinite(x) || x == 0.0) {
        return x;
    }
    if (nd >= 0) {
        if (nd > 330) {
            return x; /* beyond every digit a double has */
        }
        /* up to 309 integer digits, the point, 330 decimals, sign, NUL */
        char buf[700];
        int n = snprintf(buf, sizeof buf, "%.*f", (int)nd, x);
        if (n <= 0 || (size_t)n >= sizeof buf) {
            return x;
        }
        return strtod(buf, NULL);
    }
    double ax = fabs(x);
    if (ax >= 9007199254740992.0) {
        /* 2^53 and up: x is an integer, its decimal digits exact. Round that
         * digit string half to even at the 10**-nd place (the quotient x / p
         * below is itself rounded there). */
        char dig[400];
        int dn = snprintf(dig, sizeof dig, "%.0f", ax);
        if (dn <= 0 || (size_t)dn >= sizeof dig) {
            return x;
        }
        int64_t k = -nd;
        if (k > dn) {
            return copysign(0.0, x); /* below half of 10**k */
        }
        int head = dn - (int)k; /* digits kept */
        bool up = false;
        if (k > 0) {
            char first = dig[head]; /* the first dropped digit */
            bool rest_zero = true;
            for (int i = head + 1; i < dn; i++) {
                rest_zero = rest_zero && dig[i] == '0';
            }
            if (first > '5' || (first == '5' && !rest_zero)) {
                up = true;
            } else if (first == '5') { /* an exact half: to even */
                up = head > 0 && ((dig[head - 1] - '0') & 1) != 0;
            }
        }
        for (int i = head; i < dn; i++) {
            dig[i] = '0';
        }
        if (up) {
            int i = head - 1;
            while (i >= 0 && dig[i] == '9') {
                dig[i--] = '0';
            }
            if (i >= 0) {
                dig[i]++;
            } else { /* 99..9 carried out: a 1 and zeros */
                memmove(dig + 1, dig, (size_t)dn + 1);
                dig[0] = '1';
            }
        }
        double r = strtod(dig, NULL);
        return x < 0.0 ? -r : r;
    }
    if (nd < -22) {
        return copysign(0.0, x); /* x < 2^53 < half of 10**17 */
    }
    double p = 1.0;
    for (int64_t i = 0; i < -nd; i++) {
        p *= 10.0; /* exact up to 10**22 */
    }
    return rint(x / p) * p;
}

bool
velo_lang_strtod_erange_ok(double d)
{
    return d != 0.0 && !isinf(d);
}

/* Parse @p spec into @p sp and check it against the value's @p kind: the
 * whole of a spec's legality, shared by the render (velo_lang_format_run)
 * and the checker's verdict on a LITERAL spec (velo_lang_format_spec_ok,
 * DEC-533-6), so the two cannot disagree on what is legal. */
static bool
spec_check(velo_fmt_kind_t kind, const char *spec, size_t spec_len,
           fmt_spec_t *out, char *errmsg, size_t errmsg_cap)
{
    if (!parse_spec(spec, spec_len, out, errmsg, errmsg_cap)) {
        return false;
    }
    const fmt_spec_t sp = *out;
    /* Type-vs-kind legality (formatlang.h's doc): the float family
     * ('f'/'e'/'g') coerces an int to float, matching Python's own carve-out
     * for a numeric type char; every other mismatch is a runtime error —
     * INCLUDING a float paired with an int-radix type ('x'/'X'/'o'/'b'), a
     * clean error rather than UB. */
    if (sp.type == 'f' || sp.type == 'e' || sp.type == 'g') {
        if (kind == VELO_FMT_STR) {
            set_err_c(errmsg, errmsg_cap,
                      "format(): type '%c' is not allowed for a str value",
                      sp.type);
            return false;
        }
    } else if (sp.type == 'd' || sp.type == 'x' || sp.type == 'X' ||
               sp.type == 'o' || sp.type == 'b') {
        if (kind != VELO_FMT_INT) {
            set_err_c(errmsg, errmsg_cap,
                      "format(): type '%c' requires an "
                      "int value",
                      sp.type);
            return false;
        }
        if (sp.prec >= 0) {
            set_err_c(errmsg, errmsg_cap,
                      "format(): precision is not allowed for type '%c'",
                      sp.type);
            return false;
        }
    } else if (sp.type == 's') {
        if (kind != VELO_FMT_STR) {
            set_err(errmsg, errmsg_cap,
                    "format(): type 's' requires a str value");
            return false;
        }
    } else if (kind == VELO_FMT_INT && sp.prec >= 0) {
        /* No type char, but int + precision is exactly as meaningless as the
         * explicit 'd' + precision case above. */
        set_err(errmsg, errmsg_cap,
                "format(): precision is not allowed for an int value");
        return false;
    }
    return true;
}

bool
velo_lang_format_spec_ok(velo_fmt_kind_t kind, const char *spec,
                         size_t spec_len, char *errmsg, size_t errmsg_cap)
{
    fmt_spec_t sp;
    return spec_check(kind, spec, spec_len, &sp, errmsg, errmsg_cap);
}

long
velo_lang_format_run(char *out, size_t out_cap, velo_fmt_kind_t kind,
                     int64_t ival, double fval, const char *sval, size_t slen,
                     const char *spec, size_t spec_len, char *errmsg,
                     size_t errmsg_cap)
{
    fmt_spec_t sp;
    if (!spec_check(kind, spec, spec_len, &sp, errmsg, errmsg_cap)) {
        return -1;
    }

    char body[VELO_LANG_FORMAT_MAX + 64];
    size_t prefix_len = 0; /* the `#` radix prefix, after the sign */
    size_t body_len;
    char default_align;

    if (kind == VELO_FMT_STR) {
        size_t n = slen;
        if (sp.prec >= 0 && (size_t)sp.prec < n) {
            n = (size_t)sp.prec;
        }
        if (n > sizeof(body) - 1) {
            set_err(errmsg, errmsg_cap, "format(): result is too large");
            return -1;
        }
        memcpy(body, sval, n);
        body_len = n;
        default_align = '<';
    } else if (sp.type == 'f' || sp.type == 'e' || sp.type == 'g') {
        double v = kind == VELO_FMT_INT ? (double)ival : fval;
        int prec = sp.prec >= 0 ? (int)sp.prec : 6;
        const char *conv = sp.type == 'f'   ? "%.*f"
                           : sp.type == 'e' ? "%.*e"
                                            : "%.*g";
        const char *word = nonfinite_spelling(v);
        long n = word != NULL ? copy_word(body, sizeof(body), word)
                              : snprintf(body, sizeof(body), conv, prec, v);
        if (n < 0 || (size_t)n >= sizeof(body)) {
            set_err(errmsg, errmsg_cap, "format(): result is too large");
            return -1;
        }
        body_len = (size_t)n;
        default_align = '>';
    } else if (sp.type == 'x' || sp.type == 'X' || sp.type == 'o' ||
               sp.type == 'b') {
        /* Sign handled explicitly (Python's own rule for these types): a
         * negative value renders as '-' + the RADIX of its magnitude, never
         * as the raw two's-complement bit pattern %llx/%llo would print for a
         * negative long long. The magnitude computation avoids negating
         * INT64_MIN directly (UB) by peeling one unit off first. */
        bool neg = ival < 0;
        uint64_t umag = neg ? (uint64_t)(-(ival + 1)) + 1u : (uint64_t)ival;
        int base = sp.type == 'o' ? 8 : sp.type == 'b' ? 2 : 16;
        char digits[80];
        int n = render_uint_radix(digits, sizeof(digits), umag, base,
                                  sp.type == 'X');
        if (n < 0 || (size_t)n + (neg ? 1 : 0) > sizeof(body) - 1) {
            set_err(errmsg, errmsg_cap, "format(): result is too large");
            return -1;
        }
        size_t pos = 0;
        if (neg) {
            body[pos++] = '-';
        }
        if (sp.alt) {
            if ((size_t)n + pos + 2 > sizeof(body) - 1) {
                set_err(errmsg, errmsg_cap, "format(): result is too large");
                return -1;
            }
            body[pos++] = '0';
            body[pos++] = sp.type;
            prefix_len = 2;
        }
        memcpy(body + pos, digits, (size_t)n);
        pos += (size_t)n;
        body_len = pos;
        default_align = '>';
    } else if (kind == VELO_FMT_INT) {
        /* type == 'd', or no type at all: plain decimal. */
        int n = snprintf(body, sizeof(body), "%lld", (long long)ival);
        if (n < 0 || (size_t)n >= sizeof(body)) {
            set_err(errmsg, errmsg_cap, "format(): result is too large");
            return -1;
        }
        body_len = (size_t)n;
        default_align = '>';
    } else if (sp.prec < 0) {
        /* FLOAT with no type char AND no explicit precision: str(x)'s own
         * SHORTEST ROUND-TRIP rendering, through the one shared
         * function, so `format(x, "")` reproduces str(x) exactly, byte for
         * byte — and both backends agree, because str(x) calls the same
         * function. */
        long n = velo_lang_float_shortest_repr(body, sizeof(body), fval);
        if (n < 0) {
            set_err(errmsg, errmsg_cap, "format(): result is too large");
            return -1;
        }
        body_len = (size_t)n;
        default_align = '>';
    } else {
        /* FLOAT with no type char but an EXPLICIT precision: %g's own
         * meaning (SIGNIFICANT digits) — unchanged, since the rule
         * only touches the no-precision default above. `format(3.14159,
         * ".3")` stays `"3.14"` (3 significant digits, matching CPython). */
        const char *word = nonfinite_spelling(fval);
        long n = word != NULL
                     ? copy_word(body, sizeof(body), word)
                     : snprintf(body, sizeof(body), "%.*g", (int)sp.prec, fval);
        if (n < 0 || (size_t)n >= sizeof(body)) {
            set_err(errmsg, errmsg_cap, "format(): result is too large");
            return -1;
        }
        body_len = (size_t)n;
        default_align = '>';
    }

    char align = (char)(sp.align != '\0' ? sp.align : default_align);
    /* `=` (the `0` shortcut, DEC-533-8): the padding goes after a leading
     * sign, so the sign is written first and the rest right-aligns. A str
     * has no sign: `=` is `>` there. */
    size_t sign_len = 0;
    if (align == '=') {
        if (kind != VELO_FMT_STR && body_len > 0 && body[0] == '-') {
            sign_len = 1;
        }
        sign_len += prefix_len; /* zero pad goes after `-0x`, as Python's */
        align = '>';
    }
    size_t width = sp.width > 0 ? (size_t)sp.width : 0;
    size_t total = body_len > width ? body_len : width;
    if (total >= out_cap) {
        set_err(errmsg, errmsg_cap, "format(): result is too large");
        return -1;
    }
    size_t pad = total - body_len;
    size_t left_pad;
    size_t right_pad;
    if (align == '<') {
        left_pad = 0;
        right_pad = pad;
    } else if (align == '^') {
        left_pad = pad / 2;
        right_pad = pad - left_pad;
    } else {
        left_pad = pad;
        right_pad = 0;
    }
    size_t pos = 0;
    memcpy(out + pos, body, sign_len);
    pos += sign_len;
    memset(out + pos, (unsigned char)sp.fill, left_pad);
    pos += left_pad;
    memcpy(out + pos, body + sign_len, body_len - sign_len);
    pos += body_len - sign_len;
    memset(out + pos, (unsigned char)sp.fill, right_pad);
    pos += right_pad;
    out[pos] = '\0';
    return (long)pos;
}
