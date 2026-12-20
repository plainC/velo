/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file formatlang.h
 * @brief The `format(value, spec)` builtin's mini-language
 * (design of record: docs/string-interpolation.md).
 *
 * The full v1 grammar (a subset of Python's `format_spec`):
 *
 *   [fill]align  align in < > ^        (fill defaults to a space)
 *   #            alternate form: the 0x / 0X / 0o / 0b prefix of an
 *                int-radix type (x X o b only), after any sign
 *   0            zero-pad shortcut     (Python's SIGN-AWARE zero-pad:
 *                                      '0' fill between a number's sign
 *                                      and its digits; see
 *                                      formatlang.c's parse_spec doc)
 *   width        an unsigned integer
 *   .prec        '.' + an unsigned integer (float decimal digits under
 *                f/e, SIGNIFICANT digits under g/no type char; str
 *                truncation length; not allowed for an int type)
 *   type         f (fixed float) | e (scientific float) | g (general
 *                float, %g-style) | d (decimal int) | x/X (hex int,
 *                lower/upper) | o (octal int) | b (binary int) | s (str)
 *
 * Left out (recorded, not built — docs/string-interpolation.md §3/§6.3):
 * `!r`/`!s` conversion flags (once a `repr` exists), `sign`/`,`/`%`, a
 * nested hole inside a spec (`f"{x:{w}}"`), and multiline f-strings.
 *
 * TWO REPRESENTATIONS, ONE CORE (the pathlang.h idiom). A `str` differs by
 * backend: the VM holds a `struct velo_lang_string *`, the emitted C a
 * `velo_cgstr *`. One C function cannot take both argument shapes, and the
 * VALUE being formatted is polymorphic too (int/float/str) so codegen needs a
 * separate entry per value kind (the same reason `str()`/`int()`/`float()`
 * are bespoke-emitted rather than table-driven). @ref velo_lang_format_run is
 * the ONE core — it works over plain C scalars/byte-ranges, so both native.c's
 * VM native and the three velo_cg_format_* wrappers (static inline in cgobj.h)
 * call it and cannot
 * format the same spec two different ways.
 */
#ifndef VELO_LANG_FORMATLANG_H
#define VELO_LANG_FORMATLANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The value kind @ref velo_lang_format_run renders — velo's INT/FLOAT/str,
 *  the three v1 accepts (docs/string-interpolation.md §3: "int/float/str"). */
typedef enum velo_fmt_kind {
    VELO_FMT_INT,
    VELO_FMT_FLOAT,
    VELO_FMT_STR
} velo_fmt_kind_t;

/** Max length (bytes) of a formatted result this v1 grammar will produce,
 *  INCLUDING a `str` value with no width/precision narrowing it. A width,
 *  precision, or plain str value that would exceed it is a runtime error
 *  rather than an unbounded stack buffer — @ref velo_lang_format_run renders
 *  through one bounded local buffer, and format()'s v1 grammar is
 *  display-oriented (nothing here needs a wider field). Plain `str()` and
 *  string concatenation remain unbounded; this limit is `format()`'s own. */
#define VELO_LANG_FORMAT_MAX 4096

/**
 * @brief Parse the v1 spec at @p spec (@p spec_len bytes) and render @p kind's
 * value into @p out (@p out_cap bytes; NUL-terminated on success).
 *
 * Exactly one of the value arguments is read, selected by @p kind: @p ival for
 * VELO_FMT_INT, @p fval for VELO_FMT_FLOAT, @p sval/@p slen for VELO_FMT_STR.
 *
 * Returns the formatted length (always < @p out_cap) on success, or -1 on a
 * malformed spec, an unsupported feature, or a type-vs-value mismatch —
 * EXCEPT an int value with an explicit `f`/`e`/`g` type, which coerces to
 * float (matching Python's own carve-out); every other mismatch (a `d`/`x`/
 * `X`/`o`/`b` type on a non-int value — INCLUDING a float, so an int-radix
 * type never reads a float's bit pattern — an `f`/`e`/`g`/`d`/`x`/`X`/`o`/`b`
 * type on a str value, an `s` type on a non-str value) is a runtime error,
 * per DEC-64 (format() is typed `-> str` with no error union, so a bad spec
 * is a fault, not a recoverable value).
 * On failure a short, lowercase, `"format(): "`-prefixed message is copied
 * into @p errmsg (when non-NULL and @p errmsg_cap > 0) — pass NULL/0 where the
 * caller only needs the fault (the C backend's fault edge carries no message).
 */
long velo_lang_format_run(char *out, size_t out_cap, velo_fmt_kind_t kind,
                          int64_t ival, double fval, const char *sval,
                          size_t slen, const char *spec, size_t spec_len,
                          char *errmsg, size_t errmsg_cap);

/**
 * @brief True if @p spec (@p spec_len bytes) is a legal spec for a value of
 * @p kind -- the spec grammar plus the type-vs-kind rules, exactly the checks
 * @ref velo_lang_format_run makes before it renders (one copy: it calls this
 * check's core). The checker asks it about a LITERAL spec (an f-string
 * `{x:spec}` hole, `format(x, "spec")`), so a bad literal spec is a compile
 * error on both backends (DEC-533-6) while a runtime spec still faults with
 * the same message. On false the `"format(): "`-prefixed message is copied
 * into @p errmsg as for @ref velo_lang_format_run.
 */
bool velo_lang_format_spec_ok(velo_fmt_kind_t kind, const char *spec,
                              size_t spec_len, char *errmsg, size_t errmsg_cap);

/**
 * @brief Render @p v into @p buf as the SHORTEST decimal string that parses
 * back (via `strtod`) to the identical `double`, bit for bit — Python's
 * `repr()` / shortest-round-trip algorithm, and the ONE core
 * both backends' default float rendering shares: `str(x)`, a bare
 * `print(x)`/f-string hole with no explicit spec, and `format(x, "")` (no
 * type char AND no explicit `.prec`) all go through this function, so none
 * of them can drift from the others or between the VM and the C backend.
 *
 * Finds the shortest significant-digit count P (1..17; ISO C's
 * `DBL_DECIMAL_DIG` guarantees 17 always round-trips a finite double)
 * through `"%.<p-1>e"` — ALWAYS scientific notation regardless of magnitude,
 * unlike `"%.<p>g"`, whose OWN fixed/scientific choice is COUPLED to the
 * precision being tried (style e once the exponent >= precision). That
 * coupling is a real bug an early version of this function had: `10.0`'s
 * shortest round-trip precision is P=1 (`"1e+01"` parses back to `10.0`
 * exactly), so searching with `%.<p>g` returned `"1e+01"` instead of `"10"`.
 * The final notation is instead chosen from the found exponent alone —
 * CPython's own `repr()`/`str()` threshold (`decpt <= -4 or decpt > 16`,
 * `Python/pystrtod.c`'s format code `'r'`) — which is what correctly tells
 * `10.0` (fixed) apart from `1e+16` (scientific) even though both have the
 * shortest possible P=1, a distinction `%g`'s precision-coupled rule cannot
 * express. `inf`/`-inf`/`nan`/`0.0`/`-0.0` are handled directly: the first
 * three are spelled exactly `inf`/`-inf`/`nan` on every platform (a NaN's
 * sign bit and payload are dropped, never printf's `-nan` /
 * `-nan(ind)`; @ref velo_lang_format_run's float paths spell them the same),
 * and zero has no "first significant digit" to search for. An integer-valued
 * double (`1.0`) renders exactly as `%g` already rendered it (`"1"`, not
 * Python's `"1.0"`) — this fixes the ROUND-TRIP PRECISION bug, not the separate
 * question of Python's always-a-decimal-point spelling.
 *
 * Returns the rendered length (excluding the NUL), or -1 if @p bufsz was too
 * small to hold it. Never happens at the 32-byte buffer every call site
 * reserves: the longest possible render, `"-1.7976931348623157e+308"`
 * (`DBL_MAX`, 17 significant digits), is 25 bytes including the NUL.
 */
long velo_lang_float_shortest_repr(char *buf, size_t bufsz, double v);

/**
 * @brief True if a `strtod()` result @p d that set `errno = ERANGE` is
 * still a GOOD parse.
 *
 * `strtod` sets `ERANGE` for TWO different reasons, and only one of them is
 * a real parse failure: genuine overflow (@p d is `+-HUGE_VAL`) and
 * underflow-to-zero are not the string's value; a merely-SUBNORMAL nonzero
 * result IS the string's value (glibc, MEASURED: `strtod("5e-324", …)`
 * reports `errno = ERANGE` with @p d exactly `4.94...e-324` — the double
 * `str()` itself renders that string FROM). A bare `errno != 0` check
 * cannot tell these apart, and reads the second case as a failure it is
 * not.
 *
 * The ONE spelling of that distinction, read by the three sites that each
 * had their own copy of it before this existed: the VM's `float(s)`
 * (`string.c`'s `velo_lang_value_to_float`), the C backend's `float(s)`
 * (`cgobj.h`'s `velo_cg_strtod_ok`), and the checker's compile-time
 * `float("...")` literal check (`typecheck_sig.c`'s `check_native_call`). Call
 * it only once `errno` is confirmed nonzero — it says nothing about a
 * result that round-tripped cleanly, and does not need to (a clean parse
 * never reaches it).
 */
bool velo_lang_strtod_erange_ok(double d);

/* The C backend's three `velo_cg_format_*` wrappers (`format(<int>/<float>/
 * <str>, spec)`) are NOT here: they are static inline in cgobj.h, compiled
 * into the generated program so a spec error's message latches in the
 * PROGRAM's own fault state (the per-TU `tl_velo_cg_fault_msg`
 * of a library unit never reaches it). */

#endif /* VELO_LANG_FORMATLANG_H */
