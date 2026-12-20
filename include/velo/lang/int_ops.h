/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file int_ops.h
 * @brief Scalar semantics shared by BOTH backends: the integer `//`, `%`, `**`,
 * the wrap rule for `+ - *`, unary `-` and `abs()`, int `min`/`max`, `<<`
 * and `>>`, the `range()` count, the
 * strided slice walk (bounds, count, index), and the `hash()` builtin's
 * scalar/string mix, and the repeat-length cap.
 *
 * A leaf header (only `<stddef.h>`/`<stdint.h>`) so the ONE definition of each
 * can be included by both the bytecode VM's boxed value layer (value.h) AND the
 * C backend's boxing-free codegen runtime (cgrt.h) — without cgrt.h pulling in
 * the boxed `velo_lang_value_t`. The two backends agree exactly because they
 * call the same functions, not two copies.
 *
 * Callers guard `b != 0` and `exp >= 0` (the language raises on those before
 * reaching here); these handle only the arithmetic edge cases (the INT64_MIN
 * `a / -1` overflow).
 */
#ifndef VELO_LANG_INT_OPS_H
#define VELO_LANG_INT_OPS_H

#include <stdbool.h>
#include <stddef.h> /* size_t (velo_lang_hash_bytes) */
#include <stdint.h>

#include "velo/hashkey.h" /* the keyed-hash seam (velo_lang_hash_*) */

/** The longest result of `xs * n` / `s * n` (elements, bytes): a product past
 * it is the out-of-memory fault, before anything is allocated, on both
 * backends. */
#define VELO_LANG_REPEAT_MAX_LEN ((int64_t)INT32_MAX)

/** Whether a repeat of @p len items @p n times stays within
 * VELO_LANG_REPEAT_MAX_LEN (a count of 0 or below always does). */
static inline bool
velo_lang_repeat_fits(int64_t len, int64_t n)
{
    return len <= 0 || n <= 0 || n <= VELO_LANG_REPEAT_MAX_LEN / len;
}

/** Floored integer division (rounds toward -inf), matching Python `//`. */
static inline int64_t
velo_lang_ifloordiv(int64_t a, int64_t b)
{
    /* a / -1 overflows for INT64_MIN (signed-overflow UB / SIGFPE); the floored
     * quotient is -a, taken with a defined wrap. */
    if (b == -1) {
        return (int64_t)(0u - (uint64_t)a);
    }
    int64_t q = a / b;
    if (a % b != 0 && (a < 0) != (b < 0)) {
        q--;
    }
    return q;
}

/** Floored modulo (result takes the sign of @p b), matching Python `%`. */
static inline int64_t
velo_lang_imod(int64_t a, int64_t b)
{
    if (b == -1) {
        return 0; /* a % -1 is 0; the a/-1 path would otherwise overflow. */
    }
    int64_t r = a % b;
    if (r != 0 && (r < 0) != (b < 0)) {
        r += b;
    }
    return r;
}

/** Integer `+`/`-`/`*` with DEFINED two's-complement wrap on overflow: the C
 * signed forms are UNDEFINED on overflow (a UBSan trap, and a licence for the
 * optimiser), so compute unsigned and cast back — the same wrap every real
 * target already produces, now defined, and portable C11 (MSVC, which has no
 * -fwrapv, included; the unsigned -> int64_t conversion is modular on every
 * supported compiler). Used by the VM's typed ADD/SUB/MUL_INT (+ NEG_INT)
 * opcodes AND by the C backend for every runtime int `+ -
 * *`, unary `-` and compound `+=`/`-=` (codegen_types_ctype.c cg_int_wrap_fn):
 * the raw operator it emitted before relied on -fwrapv, and gcc folded a
 * runtime `x - x + INT64_MAX + 1` into a constant overflow -Werror=overflow
 * rejected. For a BINARY operator the emitter sequences side-effecting operands
 * into temps first, so the call's unspecified argument order is moot; a
 * compound store reads its slot as the raw `+=` did (that store's read-vs-RHS
 * order is its own question, unchanged here). At -O2 each helper is the same
 * add/sub/imul/neg the raw operator gives. A constant subtree keeps the raw
 * operator (it stays a C constant expression; a wrapping one prints its
 * fold). Python has no int overflow (bignums); Velo's int is a fixed int64
 * that wraps. */
static inline int64_t
velo_lang_iadd(int64_t a, int64_t b)
{
    return (int64_t)((uint64_t)a + (uint64_t)b);
}

static inline int64_t
velo_lang_isub(int64_t a, int64_t b)
{
    return (int64_t)((uint64_t)a - (uint64_t)b);
}

static inline int64_t
velo_lang_imul(int64_t a, int64_t b)
{
    return (int64_t)((uint64_t)a * (uint64_t)b);
}

/** Integer unary negation with the same defined wrap: `-INT64_MIN` overflows
 * signed (UB), so negate unsigned (0 - a) and cast back. */
static inline int64_t
velo_lang_ineg(int64_t a)
{
    return (int64_t)(0u - (uint64_t)a);
}

/** `abs()` of an int with the DEC-548-1 wrap: `abs(INT64_MIN)` is INT64_MIN.
 * The raw `a < 0 ? -a : a` negates INT64_MIN signed, UB in the
 * velo binary (built without -fwrapv; the VM's nat_abs fired UBSan) and only
 * accidentally defined in generated C. Both backends call this (nat_abs,
 * velo_cgabs_i64), so the wrap is one rule, pinned by an absolute row. */
static inline int64_t
velo_lang_iabs(int64_t a)
{
    return a < 0 ? velo_lang_ineg(a) : a;
}

/** `min()` of two ints, compared AS INTEGERS: the old rule widened
 * both to double, so past 2^53 two distinct ints tied and the FIRST argument
 * won (`min(2**53 + 1, 2**53)` was 2**53 + 1) on BOTH backends -- a shared
 * wrong answer parity could not see. Ties keep @p a (the earlier argument),
 * Python's rule; the VM's nat_minmax (all-int-like arguments) and the native
 * velo_cgmin_i64 both call this. (A mixed int/float call is a compile
 * error; an all-float one compares as double.) */
static inline int64_t
velo_lang_imin(int64_t a, int64_t b)
{
    return b < a ? b : a;
}

/** @p a unchanged, through a call: the C backend passes the right operand of
 * a float `-` through it. GCC folds `0.0 - x` to `-x` in its front end, at
 * every -O level, whenever it can prove x is never -0.0 (a converted int, a
 * fabs), and that is -0.0 for x == +0.0 where IEEE 754 gives 0.0 - 0.0 =
 * +0.0 (the VM's answer); a call is invisible to that fold and inlines away. */
static inline double
velo_lang_fopaque(double a)
{
    return a;
}

/** `max()` of two ints, compared as integers; see @ref velo_lang_imin. */
static inline int64_t
velo_lang_imax(int64_t a, int64_t b)
{
    return b > a ? b : a;
}

/** Whether @p b is a legal shift count: [0, 64). Outside it `<<`/`>>` FAULT
 * (VELO_LANG_FAULT_SHIFT_RANGE) on both backends; a constant count out of
 * range faults at run time too (there is no compile-time check). */
static inline int
velo_lang_ishift_ok(int64_t b)
{
    return b >= 0 && b < 64;
}

/** `a << b`: bits shifted out are lost and the result wraps
 * (`1 << 63` is INT64_MIN), computed unsigned because a signed
 * left shift of a negative value, or into the sign bit, is C UB. @p ok is 0
 * (result 0) when @p b is outside [0, 64); the CALLER raises the fault (the
 * VM's SHL_INT arm, velo_cgshl_i), as for the zero-divisor helpers. */
static inline int64_t
velo_lang_ishl(int64_t a, int64_t b, int *ok)
{
    if (!velo_lang_ishift_ok(b)) {
        *ok = 0;
        return 0;
    }
    *ok = 1;
    return (int64_t)((uint64_t)a << b);
}

/** `a >> b`: an ARITHMETIC (floored) shift, so `-8 >> 1` is -4 and `-1 >> 63`
 * is -1, Python's answer. C leaves `>>` of a negative value
 * implementation-defined; the negative arm shifts the complement unsigned
 * (the result is at most INT64_MAX, so the cast back keeps its value) and
 * complements back in int64, the arithmetic shift spelled in defined C.
 * Range rule and @p ok as @ref velo_lang_ishl. */
static inline int64_t
velo_lang_ishr(int64_t a, int64_t b, int *ok)
{
    if (!velo_lang_ishift_ok(b)) {
        *ok = 0;
        return 0;
    }
    *ok = 1;
    if (a < 0) {
        return ~(int64_t)((uint64_t)~a >> b);
    }
    return (int64_t)((uint64_t)a >> b);
}

/**
 * The element count of `range(start, stop, step)`: ceil of the
 * span over |step| when the range runs in the step's direction, else 0. The
 * span is computed UNSIGNED (two's-complement subtraction is exact whatever
 * the operands' signs) and |step| through `0u - step`, never `-step`, so
 * `range(INT64_MIN, INT64_MAX, INT64_MAX)` counts 3 and a step of INT64_MIN
 * is not a negation of INT64_MIN. The ceil is `span / |step|` plus a
 * remainder bump, not `(span + |step| - 1) / |step|` -- that sum overflows
 * uint64. A count past INT64_MAX is clamped there (a range longer than an
 * int64 can hold still iterates rather than wrapping negative).
 *
 * A ZERO step counts 0: the language FAULTS on it before or as the range is
 * built (range() step must not be zero), so here it only has to be a defined
 * empty loop rather than a division trap on the already-faulted path.
 *
 * The ONE copy for both backends: the VM's velo_lang_range_len (range.c), the
 * native range value (velo_cgrange_new, cgrt.h) and the native for-range
 * loop's count (codegen_stmt.c: the plain loop and the comprehension) all
 * call it. The resumable/coop and generator walkers (codegen_async_loop.c
 * emit_range_resumable_next, codegen_async_gen.c) keep stepping the
 * persisted loop variable instead, but leave when the next value would pass
 * the stop (`stop - v > step` unsigned, or its negative-step mirror -- the
 * same arithmetic as here), so they run this count too. Before this
 * helper the native count was `(stop - start + step - 1) / step` in signed
 * int64, which wraps (under -fwrapv) to <= 0 on a wide span, so the loop ran 0
 * times where the VM ran 3 -- a divergence, which is why the count is a helper
 * and not an emitted formula.
 */
static inline int64_t
velo_lang_irange_len(int64_t start, int64_t stop, int64_t step)
{
    uint64_t span;
    uint64_t mag;
    if (step > 0) {
        if (stop <= start) {
            return 0;
        }
        span = (uint64_t)stop - (uint64_t)start;
        mag = (uint64_t)step;
    } else if (step < 0) {
        if (stop >= start) {
            return 0;
        }
        span = (uint64_t)start - (uint64_t)stop;
        mag = (uint64_t)0 - (uint64_t)step; /* |step|, no negation UB */
    } else {
        return 0;
    }
    uint64_t count = span / mag + (span % mag != 0 ? 1 : 0);
    return count > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)count;
}

/**
 * `sum(range)` from @p init: @p len elements `start + j * step`, added with
 * the int `+`'s wrap. In closed form, `len * start + step * len * (len - 1) /
 * 2`, all modulo 2^64, which is the wrapping loop's own answer (a sum mod 2^64
 * is order-free); the halving divides whichever of len and len - 1 is even, so
 * no bit is lost. @p len is velo_lang_irange_len's count, the one both
 * backends store; it is capped at INT64_MAX, so a range of more elements than
 * that sums its first INT64_MAX ones (a loop could never finish one). The ONE
 * copy: the VM's nat_sum and the native velo_cgrange_sum (cgrt.h) both call it.
 */
static inline int64_t
velo_lang_irange_sum(int64_t start, int64_t step, int64_t len, int64_t init)
{
    if (len <= 0) {
        return init;
    }
    uint64_t n = (uint64_t)len;
    uint64_t tri = (n % 2 == 0) ? (n / 2) * (n - 1) : n * ((n - 1) / 2);
    return (int64_t)((uint64_t)init + n * (uint64_t)start +
                     (uint64_t)step * tri);
}

/**
 * The index the @p j-th element of a strided walk reads: `lo + j * step`,
 * computed unsigned. A slice walk must not carry `k += step` as
 * its loop increment, which advances `k` ONCE MORE after the last element --
 * `xs[1::INT64_MAX]` computes `1 + INT64_MAX` there, signed overflow UB in
 * the velo binary (UBSan fired at all four walks). For every j below the
 * element count (@ref velo_lang_slice_count) the result is a real index, so
 * the product cannot leave the container, and nothing is computed past the
 * last one. The four walks (velo_cglist_walk in cgkeyed.h, the native str
 * slice in cgobj.h, velo_lang_list_copy_into's cell arm in list.c, the VM's
 * str slice in vm_ops_list.inc) read it per iteration.
 */
static inline int64_t
velo_lang_islice_at(int64_t lo, int64_t step, int64_t j)
{
    return (int64_t)((uint64_t)lo + (uint64_t)j * (uint64_t)step);
}

/**
 * One Neumaier (improved Kahan-Babuska) step of a float `sum`: adds @p x into
 * the running sum @p *acc and the rounding error it dropped into @p *comp.
 * CPython 3.12+'s float `sum` runs this step. Only IEEE `+`, `-` and
 * comparisons, so both backends and every compiler agree bit for bit. The ONE
 * copy: velo_cglist_sum_f64 / velo_cglist_sum_i64_f64 (cgkeyed.h) and
 * velo_lang_irange_sum_f64 below run it, and the VM calls those.
 */
static inline void
velo_lang_fsum_step(double *acc, double *comp, double x)
{
    double t = *acc + x;
    double a = *acc < 0 ? -*acc : *acc;
    double b = x < 0 ? -x : x;
    if (a >= b) {
        *comp += (*acc - t) + x;
    } else {
        *comp += (x - t) + *acc;
    }
    *acc = t;
}

/** A float fold's answer: the running sum plus the carried error, the error
 *  dropped when it is not finite (an overflowing run keeps the plain sum's
 *  inf / nan, as CPython does). */
static inline double
velo_lang_fsum_done(double acc, double comp)
{
    if (comp != 0.0 && comp - comp == 0.0) {
        acc += comp;
    }
    return acc;
}

/**
 * `sum(range, start)` with a float @p init: every element `start + j * step`
 * (wrapped as the int walk's) converted to double and folded with
 * velo_lang_fsum_step in order; no closed form is bit-exact. @p len is
 * velo_lang_irange_len's count.
 */
static inline double
velo_lang_irange_sum_f64(int64_t start, int64_t step, int64_t len, double init)
{
    double acc = init;
    double comp = 0.0;
    for (int64_t j = 0; j < len; j++) {
        velo_lang_fsum_step(&acc, &comp,
                            (double)velo_lang_islice_at(start, step, j));
    }
    return velo_lang_fsum_done(acc, comp);
}

/** Integer power for @p exp >= 0 (int64 wraps on overflow, via unsigned). */
static inline int64_t
velo_lang_ipow(int64_t base, int64_t exp)
{
    uint64_t r = 1;
    uint64_t b = (uint64_t)base;
    while (exp > 0) {
        if (exp & 1) {
            r *= b;
        }
        b *= b;
        exp >>= 1;
    }
    return (int64_t)r;
}

/**
 * Python slice-bound normalisation (step 2): given a
 * container length @p len, an optional @p start / @p stop, and a NONZERO
 * @p step, produce the walk endpoints [*lo, *hi) for a strided copy — the
 * walk reads element `velo_lang_islice_at(*lo, step, j)` for each `j` below
 * `velo_lang_slice_count(*lo, *hi, step)` (never a `k += step` increment).
 * Matches CPython's
 * `slice.indices()` exactly, including the negative-step defaults (a bare
 * `[::-1]` walks *lo = len-1 down to *hi = -1) and the "index from the end"
 * adjustment for a negative @p start / @p stop. @p step's SIGN also picks the
 * defaults: an omitted @p start defaults to 0 (step > 0) or len-1 (step < 0);
 * an omitted @p stop defaults to len (step > 0) or -1 (step < 0) — the
 * sentinel one past the last reachable index in that direction, distinct from
 * every real index. @p has_start / @p has_stop are 0 for an omitted bound.
 *
 * Unlike the old step-1-only form, *hi is NOT clamped to be >= *lo (or <= *lo
 * for a negative step): a reversed request (e.g. `xs[3:1]`, step 1) leaves
 * *hi < *lo, and @ref velo_lang_slice_count reads zero elements from that —
 * the same result, computed the general way instead of by a special-cased
 * clamp. @p step must be nonzero: the CALLER checks (a static zero step is a
 * compile error; a dynamic zero step is a runtime fault — see range()'s own
 * check, which this mirrors).
 *
 * Shared so the bytecode VM and the C backend slice a string/list
 * byte-for-byte identically.
 */
static inline void
velo_lang_slice_bounds(int64_t len, int has_start, int64_t start, int has_stop,
                       int64_t stop, int64_t step, int64_t *lo, int64_t *hi)
{
    int64_t a;
    int64_t b;
    if (step > 0) {
        if (has_start) {
            a = start;
            if (a < 0) {
                a += len;
                if (a < 0) {
                    a = 0;
                }
            } else if (a > len) {
                a = len;
            }
        } else {
            a = 0;
        }
        if (has_stop) {
            b = stop;
            if (b < 0) {
                b += len;
                if (b < 0) {
                    b = 0;
                }
            } else if (b > len) {
                b = len;
            }
        } else {
            b = len;
        }
    } else {
        /* The DEFAULT sentinels (len-1 / -1) are assigned directly, NEVER
         * through the negative-index "count from the end" adjustment below:
         * that adjustment is only for a bound the caller actually supplied.
         * The default stop sentinel -1 is itself always < 0, so folding the
         * two paths (as an earlier version of this function did) shifts it
         * by `+= len` into len-1 — collapsing a bare `[::-1]` to an EMPTY
         * result. Caught by the parity/codegen reversal pins. */
        if (has_start) {
            a = start;
            if (a < 0) {
                a += len;
                if (a < 0) {
                    a = -1;
                }
            } else if (a >= len) {
                a = len - 1;
            }
        } else {
            a = len - 1;
        }
        if (has_stop) {
            b = stop;
            if (b < 0) {
                b += len;
                if (b < 0) {
                    b = -1;
                }
            } else if (b >= len) {
                b = len - 1;
            }
        } else {
            b = -1;
        }
    }
    *lo = a;
    *hi = b;
}

/**
 * The element count of a strided walk from @p lo (inclusive) to @p hi
 * (exclusive) by nonzero @p step — the number of copies a slice's strided
 * loop performs. NOT `(hi - lo) / step`: the walk can overshoot @p hi without
 * landing on it exactly (`velo_lang_slice_bounds(_, 1, 1, 1, 9, 3, ...)` walks
 * 1, 4, 7 — 3 elements, not `(9-1)/3 == 2`). Matches CPython's
 * `PySlice_AdjustIndices` return value. Zero when @p lo/@p hi are already in
 * the "no elements" order for @p step's sign (lo >= hi for a positive step,
 * lo <= hi for a negative one) — which is how a reversed or empty slice
 * request reads back as zero without `velo_lang_slice_bounds` itself having
 * to clamp for it.
 *
 * @p step's magnitude is taken through an UNSIGNED negation (`0u - step`),
 * never `-step`: a runtime `xs[::k]` with `k == INT64_MIN` (reachable —
 * `k` need only be computed, not written as a literal the checker could
 * catch) makes `-step` negate `INT64_MIN`, which overflows signed and is UB.
 * Found by the velo-reviewer's UBSan probe on this exact program; the
 * `+= len` adjustments in @ref velo_lang_slice_bounds are NOT at the same
 * risk — @p len is always >= 0, so a bound is adjusted only while already
 * negative, and adding a non-negative to a negative cannot overflow.
 */
static inline int64_t
velo_lang_slice_count(int64_t lo, int64_t hi, int64_t step)
{
    if (step > 0) {
        return lo < hi ? (hi - lo - 1) / step + 1 : 0;
    }
    uint64_t mag = (uint64_t)0 - (uint64_t)step; /* |step|, no negation UB */
    return lo > hi ? (int64_t)((uint64_t)(lo - hi - 1) / mag) + 1 : 0;
}

/**
 * The `hash()` builtin's integer hash: a hashable scalar (int/bool/char/enum,
 * all int-represented), THE int-like hash every keyed container uses
 * (velo/hashkey.h), so `hash(5)` agrees on both backends and with the index.
 */
static inline int64_t
velo_lang_hash_i64(int64_t v)
{
    return velo_hash_i64(v);
}

/**
 * The `hash()` builtin's string hash over @p len bytes at @p p: THE str /
 * bytes hash every keyed container uses (velo/hashkey.h).
 */
static inline int64_t
velo_lang_hash_bytes(const char *p, size_t len)
{
    return velo_hash_bytes(p, len);
}

/** Is @p cap a capacity `Chan(n)` takes? */
static inline bool
velo_lang_chan_cap_ok(int64_t cap)
{
    return cap >= 1 && cap <= INT32_MAX;
}

#endif /* VELO_LANG_INT_OPS_H */
