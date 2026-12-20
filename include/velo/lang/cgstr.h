/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgstr.h
 * @brief THE ONE string span core both backends call (*
 * docs/vm-native-strings-design.md §3.1, DEC-533-2 (a)).
 *
 * Every function here is a NON-ALLOCATING algorithm over `(bytes, len)`
 * spans: equality and ordering, substring search, prefix/suffix tests, the
 * ASCII class and case tables, the strip bounds, the replace and join
 * size/fill pairs, the split and splitlines SCANNERS, and the numeric
 * parse. (The index rule is cgkeyed.h's velo_cglist_index, which `s[i]` on
 * both backends and every native list already share.) Each backend keeps only a
 * thin wrapper that owns the allocation and the error contract:
 *   - the VM (native.c, string.c, dict.c, list.c, vm.c's opcode fragments)
 *     mints a pooled `struct velo_lang_string` and reports through its native
 *     ctx or a conversion status;
 *   - the C backend (cgobj.h's `velo_cgstr_*` / `velo_cg_*` helpers, under the
 *     names the emitter writes) allocates from the task arena and latches
 *     through cgrt.h.
 * So an operation has one implementation, and the two backends can only
 * disagree on what each wrapper does with the result, never on the result.
 *
 * THE LENGTH RULE: a function here reads exactly `len` bytes and never relies
 * on a terminator (a string may ALIAS a slice of a larger buffer, as
 * cgfile.h's `lines()` does and every append does, velo_cgstr_append). A C
 * reader asks velo_cgstr_cstr. The one exception is the `_cstr` parse pair,
 * whose contract is a caller-supplied terminated copy (strtoll/strtod need
 * one); @ref velo_cgstr_span_parse_i64 makes that copy into a caller buffer.
 *
 * Dialect: ISO C11 `static inline`, every identifier `velo__`-prefixed, so the
 * header can sit inside an emitted unit (MSVC C mode included: no VLAs, no
 * statement expressions). Depends on the leaf headers formatlang.h and
 * int_ops.h only -- never cgrt.h (its thread-local fault latch would give a VM
 * unit a private, never-bound latch) and never value.h (the VM's tagged slot
 * the emitted C must not see); scripts/check-header-weight.sh enforces both.
 */
#ifndef VELO_LANG_CGSTR_H
#define VELO_LANG_CGSTR_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h> /* strtoll/strtod (the parse core) */
#include <string.h>

#include "velo/lang/formatlang.h" /* velo_lang_strtod_erange_ok */
#include "velo/lang/int_ops.h"    /* VELO_LANG_REPEAT_MAX_LEN */

/** The native string: its bytes and length. The C backend's value type
 *  (cgobj.h), declared here so the span core and the VM can name it. */
typedef struct velo_cgstr {
    const char *velo__bytes;
    int64_t velo__len;
} velo_cgstr;

/* --- equality and ordering ------------------------------------------------ */

/** `a == b` on two spans: the same length and the same bytes. */
static inline bool
velo_cgstr_span_eq(const char *velo__a, int64_t velo__alen, const char *velo__b,
                   int64_t velo__blen)
{
    return velo__alen == velo__blen &&
           (velo__alen == 0 ||
            memcmp(velo__a, velo__b, (size_t)velo__alen) == 0);
}

/** `a == b` on two `str | None` (or `bytes | None`) values, the NULL
 *  string being None (docs/optional-design.md DEC-OPT-8): None equals only
 *  None. Both backends' one copy (the VM's EQ_OPT_PTR, the C backend's
 *  optional `==`). */
static inline bool
velo_cgstr_opt_eq(const velo_cgstr *velo__a, const velo_cgstr *velo__b)
{
    if (velo__a == NULL || velo__b == NULL) {
        return velo__a == velo__b;
    }
    return velo_cgstr_span_eq(velo__a->velo__bytes, velo__a->velo__len,
                              velo__b->velo__bytes, velo__b->velo__len);
}

/** str() of a `str | None` (DEC-OPT-8): the string itself, or the text
 *  `None` for the NULL string -- a shared constant, as strings are
 *  immutable (the velo_cg_oom_str precedent). */
static inline velo_cgstr *
velo_cgstr_or_none(velo_cgstr *velo__s)
{
    static velo_cgstr velo__none = {"None", 4};
    return velo__s != NULL ? velo__s : &velo__none;
}

/** Byte-lexicographic ordering (unsigned bytes): -1, 0 or 1. A shared prefix
 *  sorts the shorter span first ("ab" < "abc"). */
static inline int
velo_cgstr_span_cmp(const char *velo__a, int64_t velo__alen,
                    const char *velo__b, int64_t velo__blen)
{
    int64_t velo__n = velo__alen < velo__blen ? velo__alen : velo__blen;
    int velo__c = velo__n > 0 ? memcmp(velo__a, velo__b, (size_t)velo__n) : 0;
    if (velo__c != 0) {
        return velo__c < 0 ? -1 : 1;
    }
    if (velo__alen != velo__blen) {
        return velo__alen < velo__blen ? -1 : 1;
    }
    return 0;
}

/* --- search --------------------------------------------------------------- */

/** THE substring search: the byte offset of the first @p velo__sub in
 *  @p velo__s, or -1. The empty pattern matches at 0. `s.find(sub)` and
 *  `sub in s` on both backends are this function. */
static inline int64_t
velo_cgstr_span_find(const char *velo__s, int64_t velo__slen,
                     const char *velo__sub, int64_t velo__sublen)
{
    if (velo__sublen == 0) {
        return 0;
    }
    for (int64_t velo__i = 0; velo__i + velo__sublen <= velo__slen; velo__i++) {
        if (memcmp(velo__s + velo__i, velo__sub, (size_t)velo__sublen) == 0) {
            return velo__i;
        }
    }
    return -1;
}

/** `s.find(sub, start)`: @ref velo_cgstr_span_find over the tail from byte
 *  offset @p velo__start (a negative one counts from the end, below 0 clamps
 *  to 0; past the end answers -1), the result an offset into @p velo__s. */
static inline int64_t
velo_cgstr_span_find_from(const char *velo__s, int64_t velo__slen,
                          const char *velo__sub, int64_t velo__sublen,
                          int64_t velo__start)
{
    if (velo__start < 0) {
        velo__start =
            velo__start + velo__slen < 0 ? 0 : velo__start + velo__slen;
    }
    if (velo__start > velo__slen) {
        return -1;
    }
    int64_t velo__at =
        velo_cgstr_span_find(velo__s + velo__start, velo__slen - velo__start,
                             velo__sub, velo__sublen);
    return velo__at < 0 ? -1 : velo__at + velo__start;
}

/** Does @p velo__s begin with @p velo__p? */
static inline bool
velo_cgstr_span_startswith(const char *velo__s, int64_t velo__slen,
                           const char *velo__p, int64_t velo__plen)
{
    return velo__plen <= velo__slen &&
           (velo__plen == 0 ||
            memcmp(velo__s, velo__p, (size_t)velo__plen) == 0);
}

/** Does @p velo__s end with @p velo__p? */
static inline bool
velo_cgstr_span_endswith(const char *velo__s, int64_t velo__slen,
                         const char *velo__p, int64_t velo__plen)
{
    return velo__plen <= velo__slen &&
           (velo__plen == 0 || memcmp(velo__s + velo__slen - velo__plen,
                                      velo__p, (size_t)velo__plen) == 0);
}

/* --- the ASCII class and case tables ---------------------------------------
 *
 * Explicit ranges, never <ctype.h>: under a non-"C" locale toupper/isspace
 * can rewrite bytes >= 0x80 and corrupt a UTF-8 string mid-sequence, and the
 * emitted C runs under the USER's locale. Non-ASCII bytes pass through
 * untouched BY CONSTRUCTION. The names are the C backend's (emitted code
 * passes them as predicates); the VM calls the same functions. */

static inline bool
velo_cg_cp_digit(unsigned char velo__c)
{
    return velo__c >= '0' && velo__c <= '9';
}
static inline bool
velo_cg_cp_alpha(unsigned char velo__c)
{
    return (velo__c >= 'a' && velo__c <= 'z') ||
           (velo__c >= 'A' && velo__c <= 'Z');
}
static inline bool
velo_cg_cp_alnum(unsigned char velo__c)
{
    return velo_cg_cp_digit(velo__c) || velo_cg_cp_alpha(velo__c);
}
/** The whitespace set: `strip()` removes it and `isspace()` tests it. */
static inline bool
velo_cg_cp_space(unsigned char velo__c)
{
    return velo__c == ' ' || velo__c == '\t' || velo__c == '\n' ||
           velo__c == '\r' || velo__c == '\v' || velo__c == '\f';
}
/* if+return, not a ternary: the conditional operator re-promotes both
 * (char) branches to int, re-creating the narrowing the cast avoids. */
static inline char
velo_cg_cp_to_upper(unsigned char velo__c)
{
    if (velo__c >= 'a' && velo__c <= 'z') {
        return (char)(velo__c - 'a' + 'A');
    }
    return (char)velo__c;
}
static inline char
velo_cg_cp_to_lower(unsigned char velo__c)
{
    if (velo__c >= 'A' && velo__c <= 'Z') {
        return (char)(velo__c - 'A' + 'a');
    }
    return (char)velo__c;
}

/** Python `str.isX()`: non-empty AND every byte satisfies @p velo__pred. */
static inline bool
velo_cgstr_span_all(const char *velo__s, int64_t velo__len,
                    bool (*velo__pred)(unsigned char))
{
    if (velo__len == 0) {
        return false;
    }
    for (int64_t velo__i = 0; velo__i < velo__len; velo__i++) {
        if (!velo__pred((unsigned char)velo__s[velo__i])) {
            return false;
        }
    }
    return true;
}

/** The same classification for a CHAR receiver (an int64 code point): a
 *  non-ASCII one (> 127) is in no class, an ASCII one reuses the SAME ranges
 *  as the str path. */
static inline bool
velo_cgchar_class(int64_t velo__cp, bool (*velo__pred)(unsigned char))
{
    return velo__cp >= 0 && velo__cp <= 127 &&
           velo__pred((unsigned char)velo__cp);
}
static inline bool
velo_cgchar_isdigit(int64_t velo__cp)
{
    return velo_cgchar_class(velo__cp, velo_cg_cp_digit);
}
static inline bool
velo_cgchar_isalpha(int64_t velo__cp)
{
    return velo_cgchar_class(velo__cp, velo_cg_cp_alpha);
}
static inline bool
velo_cgchar_isalnum(int64_t velo__cp)
{
    return velo_cgchar_class(velo__cp, velo_cg_cp_alnum);
}
static inline bool
velo_cgchar_isspace(int64_t velo__cp)
{
    return velo_cgchar_class(velo__cp, velo_cg_cp_space);
}

/** `upper()`: write @p velo__len case-mapped bytes of @p velo__src to
 *  @p velo__dst (which may BE @p velo__src: each byte is read before it is
 *  written). */
static inline void
velo_cgstr_span_upper(char *velo__dst, const char *velo__src, int64_t velo__len)
{
    for (int64_t velo__k = 0; velo__k < velo__len; velo__k++) {
        velo__dst[velo__k] =
            velo_cg_cp_to_upper((unsigned char)velo__src[velo__k]);
    }
}
/** `lower()`: as @ref velo_cgstr_span_upper. */
static inline void
velo_cgstr_span_lower(char *velo__dst, const char *velo__src, int64_t velo__len)
{
    for (int64_t velo__k = 0; velo__k < velo__len; velo__k++) {
        velo__dst[velo__k] =
            velo_cg_cp_to_lower((unsigned char)velo__src[velo__k]);
    }
}

/* --- strip ---------------------------------------------------------------- */

/** `strip()`: the kept range `[*lo, *hi)` after dropping the leading and
 *  trailing bytes of the whitespace set (@ref velo_cg_cp_space). */
static inline void
velo_cgstr_span_strip_bounds(const char *velo__s, int64_t velo__len,
                             int64_t *velo__lo_out, int64_t *velo__hi_out)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = velo__len;
    while (velo__lo < velo__hi &&
           velo_cg_cp_space((unsigned char)velo__s[velo__lo])) {
        velo__lo++;
    }
    while (velo__hi > velo__lo &&
           velo_cg_cp_space((unsigned char)velo__s[velo__hi - 1])) {
        velo__hi--;
    }
    *velo__lo_out = velo__lo;
    *velo__hi_out = velo__hi;
}

/* --- trim with a character set, rfind, count, prefix/suffix, case shapes ----
 *
 * ASCII-only like upper()/lower(): a byte >= 0x80 is never cased and is in no
 * class. The one exception is trim's character SET, read as UTF-8 characters
 * so stripping a multi-byte character removes all of it, never half. */

/** The byte length of the UTF-8 sequence led by @p velo__lead, clamped to the
 *  @p velo__avail bytes left (a stray continuation byte is one byte). */
static inline int64_t
velo_cgstr_span_u8_len(unsigned char velo__lead, int64_t velo__avail)
{
    int64_t velo__n = velo__lead >= 0xF0   ? 4
                      : velo__lead >= 0xE0 ? 3
                      : velo__lead >= 0xC0 ? 2
                                           : 1;
    return velo__n < velo__avail ? velo__n : velo__avail;
}

/** Is the UTF-8 character at @p velo__s (up to @p velo__n bytes) in the set
 *  @p velo__chars? A set that is itself valid UTF-8 only matches whole
 *  characters. */
static inline bool
velo_cgstr_span_in_set(const char *velo__s, int64_t velo__n,
                       const char *velo__chars, int64_t velo__clen)
{
    const char *velo__hay = velo__chars;
    const char *velo__pat = velo__s;
    return velo__n > 0 &&
           velo_cgstr_span_find(velo__hay, velo__clen, velo__pat, velo__n) >= 0;
}

/** `lstrip/rstrip/strip(chars)`: the kept range `[*lo, *hi)` after dropping
 *  the leading (@p velo__left) and trailing (@p velo__right) characters that
 *  are in @p velo__chars; a NULL @p velo__chars is the whitespace set. */
static inline void
velo_cgstr_span_trim_bounds(const char *velo__s, int64_t velo__len,
                            const char *velo__chars, int64_t velo__clen,
                            bool velo__left, bool velo__right,
                            int64_t *velo__lo_out, int64_t *velo__hi_out)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = velo__len;
    while (velo__left && velo__lo < velo__hi) {
        unsigned char velo__c = (unsigned char)velo__s[velo__lo];
        int64_t velo__n =
            velo__chars == NULL
                ? 1
                : velo_cgstr_span_u8_len(velo__c, velo__hi - velo__lo);
        bool velo__in =
            velo__chars == NULL
                ? velo_cg_cp_space(velo__c)
                : velo_cgstr_span_in_set(velo__s + velo__lo, velo__n,
                                         velo__chars, velo__clen);
        if (!velo__in) {
            break;
        }
        velo__lo += velo__n;
    }
    while (velo__right && velo__hi > velo__lo) {
        int64_t velo__st = velo__hi - 1;
        if (velo__chars != NULL) {
            while (velo__st > velo__lo &&
                   ((unsigned char)velo__s[velo__st] & 0xC0) == 0x80) {
                velo__st--;
            }
        }
        bool velo__in = velo__chars == NULL
                            ? velo_cg_cp_space((unsigned char)velo__s[velo__st])
                            : velo_cgstr_span_in_set(velo__s + velo__st,
                                                     velo__hi - velo__st,
                                                     velo__chars, velo__clen);
        if (!velo__in) {
            break;
        }
        velo__hi = velo__st;
    }
    *velo__lo_out = velo__lo;
    *velo__hi_out = velo__hi;
}

/** `rfind(sub)`: the byte offset of the LAST @p velo__sub in @p velo__s, or
 *  -1. The empty pattern matches at the end. */
static inline int64_t
velo_cgstr_span_rfind(const char *velo__s, int64_t velo__slen,
                      const char *velo__sub, int64_t velo__sublen)
{
    for (int64_t velo__i = velo__slen - velo__sublen; velo__i >= 0; velo__i--) {
        if (velo__sublen == 0 ||
            memcmp(velo__s + velo__i, velo__sub, (size_t)velo__sublen) == 0) {
            return velo__i;
        }
    }
    return -1;
}

/** `count(sub)`: the non-overlapping matches, left to right. The empty
 *  pattern matches between every pair of bytes (len + 1). */
static inline int64_t
velo_cgstr_span_count(const char *velo__s, int64_t velo__slen,
                      const char *velo__sub, int64_t velo__sublen)
{
    if (velo__sublen == 0) {
        return velo__slen + 1;
    }
    int64_t velo__n = 0;
    int64_t velo__i = 0;
    while (velo__i + velo__sublen <= velo__slen) {
        if (memcmp(velo__s + velo__i, velo__sub, (size_t)velo__sublen) == 0) {
            velo__n++;
            velo__i += velo__sublen;
        } else {
            velo__i++;
        }
    }
    return velo__n;
}

/** `title()`: the first cased letter of each run of letters upper, the rest
 *  lower (so `they're` is `They'Re`, as in Python). May be in place. */
static inline void
velo_cgstr_span_title(char *velo__dst, const char *velo__src, int64_t velo__len)
{
    bool velo__prev = false;
    for (int64_t velo__k = 0; velo__k < velo__len; velo__k++) {
        unsigned char velo__c = (unsigned char)velo__src[velo__k];
        bool velo__a = velo_cg_cp_alpha(velo__c);
        if (!velo__a) {
            velo__dst[velo__k] = (char)velo__c;
        } else if (velo__prev) {
            velo__dst[velo__k] = velo_cg_cp_to_lower(velo__c);
        } else {
            velo__dst[velo__k] = velo_cg_cp_to_upper(velo__c);
        }
        velo__prev = velo__a;
    }
}

/** `capitalize()`: the first byte upper, every other lower. May be in place. */
static inline void
velo_cgstr_span_capitalize(char *velo__dst, const char *velo__src,
                           int64_t velo__len)
{
    for (int64_t velo__k = 0; velo__k < velo__len; velo__k++) {
        unsigned char velo__c = (unsigned char)velo__src[velo__k];
        if (velo__k == 0) {
            velo__dst[velo__k] = velo_cg_cp_to_upper(velo__c);
        } else {
            velo__dst[velo__k] = velo_cg_cp_to_lower(velo__c);
        }
    }
}

/** `swapcase()`: upper becomes lower and lower becomes upper. */
static inline void
velo_cgstr_span_swapcase(char *velo__dst, const char *velo__src,
                         int64_t velo__len)
{
    for (int64_t velo__k = 0; velo__k < velo__len; velo__k++) {
        unsigned char velo__c = (unsigned char)velo__src[velo__k];
        if (velo__c >= 'a' && velo__c <= 'z') {
            velo__dst[velo__k] = velo_cg_cp_to_upper(velo__c);
        } else {
            velo__dst[velo__k] = velo_cg_cp_to_lower(velo__c);
        }
    }
}

/** `islower()` (@p velo__want_upper false) / `isupper()` (true): at least one
 *  cased byte and none of the other case. */
static inline bool
velo_cgstr_span_is_cased(const char *velo__s, int64_t velo__len,
                         bool velo__want_upper)
{
    bool velo__seen = false;
    for (int64_t velo__k = 0; velo__k < velo__len; velo__k++) {
        unsigned char velo__c = (unsigned char)velo__s[velo__k];
        bool velo__up = velo__c >= 'A' && velo__c <= 'Z';
        bool velo__lo = velo__c >= 'a' && velo__c <= 'z';
        if (velo__want_upper ? velo__lo : velo__up) {
            return false;
        }
        velo__seen = velo__seen || velo__up || velo__lo;
    }
    return velo__seen;
}

/* --- replace -------------------------------------------------------------- */

/** How many non-overlapping, left-to-right matches of @p velo__o
 *  `s.replace(o, w[, limit])` replaces: all of them for a negative
 *  @p velo__limit, else at most that many. An EMPTY @p velo__o matches
 *  nowhere: the result is @p velo__s unchanged (DEC-533-7 is S5's ruling, not
 *  this core's). */
static inline int64_t
velo_cgstr_span_replace_count(const char *velo__s, int64_t velo__slen,
                              const char *velo__o, int64_t velo__olen,
                              int64_t velo__limit)
{
    int64_t velo__count = 0;
    if (velo__olen == 0) {
        return 0;
    }
    for (int64_t velo__i = 0; velo__i + velo__olen <= velo__slen &&
                              (velo__limit < 0 || velo__count < velo__limit);) {
        if (memcmp(velo__s + velo__i, velo__o, (size_t)velo__olen) == 0) {
            velo__count++;
            velo__i += velo__olen;
        } else {
            velo__i++;
        }
    }
    return velo__count;
}

/** The exact result length of a replace with @p velo__count matches. Written
 *  so it never UNDERFLOWS for a replacement shorter than the pattern: subtract
 *  what the matches remove (at most @p velo__slen -- each match consumed
 *  @p velo__olen DISTINCT bytes) before adding what they put back. */
static inline int64_t
velo_cgstr_span_replace_len(int64_t velo__slen, int64_t velo__olen,
                            int64_t velo__wlen, int64_t velo__count)
{
    return velo__slen - velo__count * velo__olen + velo__count * velo__wlen;
}

/** Write the replaced string to @p velo__dst (exactly
 *  @ref velo_cgstr_span_replace_len bytes, no terminator): the same greedy
 *  left-to-right, non-overlapping scan as @ref velo_cgstr_span_replace_count
 *  under the same @p velo__limit, so it matches at exactly the offsets the
 *  count did. Returns the bytes written. */
static inline int64_t
velo_cgstr_span_replace_fill(char *velo__dst, const char *velo__s,
                             int64_t velo__slen, const char *velo__o,
                             int64_t velo__olen, const char *velo__w,
                             int64_t velo__wlen, int64_t velo__limit)
{
    int64_t velo__bi = 0;
    int64_t velo__done = 0;
    for (int64_t velo__i = 0; velo__i < velo__slen;) {
        if (velo__olen > 0 && velo__i + velo__olen <= velo__slen &&
            (velo__limit < 0 || velo__done < velo__limit) &&
            memcmp(velo__s + velo__i, velo__o, (size_t)velo__olen) == 0) {
            if (velo__wlen > 0) {
                memcpy(velo__dst + velo__bi, velo__w, (size_t)velo__wlen);
            }
            velo__bi += velo__wlen;
            velo__i += velo__olen;
            velo__done++;
        } else {
            velo__dst[velo__bi++] = velo__s[velo__i++];
        }
    }
    return velo__bi;
}

/* --- justify -------------------------------------------------------------- */

/** How many characters (UTF-8 code points) @p velo__s holds: the bytes that
 *  are not continuation bytes. `ljust`/`rjust`/`center`/`zfill` measure the
 *  width in these, as Python does. */
static inline int64_t
velo_cgstr_span_nchars(const char *velo__s, int64_t velo__slen)
{
    int64_t velo__n = 0;
    for (int64_t velo__i = 0; velo__i < velo__slen; velo__i++) {
        velo__n += ((unsigned char)velo__s[velo__i] & 0xC0) != 0x80;
    }
    return velo__n;
}

/** Which side the padding of @ref velo_cgstr_span_just_fill goes on. */
typedef enum velo_cgstr_just {
    VELO_CGSTR_JUST_LEFT,   /**< `ljust`: s, then the fill. */
    VELO_CGSTR_JUST_RIGHT,  /**< `rjust`: the fill, then s. */
    VELO_CGSTR_JUST_CENTER, /**< `center`: CPython's split of the padding. */
} velo_cgstr_just_t;

/** The padding characters a justify adds: @p velo__width less the characters
 *  of the string, never negative. */
static inline int64_t
velo_cgstr_span_pad(int64_t velo__nchars, int64_t velo__width)
{
    return velo__width > velo__nchars ? velo__width - velo__nchars : 0;
}

/** The byte length of a justified string, or -1 when the padding takes it past
 *  VELO_LANG_REPEAT_MAX_LEN (the caller takes its allocation-failure edge
 *  before it allocates, as a repeat does). A string already past the cap that
 *  needs no padding is returned as it is. */
static inline int64_t
velo_cgstr_span_just_len(int64_t velo__slen, int64_t velo__pad,
                         int64_t velo__filllen)
{
    int64_t velo__room = VELO_LANG_REPEAT_MAX_LEN - velo__slen;
    if (velo__filllen > 0 && velo__pad > 0 &&
        (velo__room < 0 || velo__pad > velo__room / velo__filllen)) {
        return -1;
    }
    return velo__slen + velo__pad * velo__filllen;
}

/** Write the justified string (exactly the @ref velo_cgstr_span_just_len
 *  bytes, no terminator): @p velo__pad copies of the one-character
 *  @p velo__fill around @p velo__s. `center` puts the extra character on the
 *  left when the string's width and the padding are both odd (CPython). */
static inline int64_t
velo_cgstr_span_just_fill(char *velo__dst, const char *velo__s,
                          int64_t velo__slen, int64_t velo__pad,
                          const char *velo__fill, int64_t velo__filllen,
                          velo_cgstr_just_t velo__how, int64_t velo__width)
{
    int64_t velo__left = velo__how == VELO_CGSTR_JUST_RIGHT ? velo__pad : 0;
    if (velo__how == VELO_CGSTR_JUST_CENTER) {
        velo__left = velo__pad / 2 + (velo__pad & velo__width & 1);
    }
    int64_t velo__bi = 0;
    for (int64_t velo__k = 0; velo__k < velo__left; velo__k++) {
        memcpy(velo__dst + velo__bi, velo__fill, (size_t)velo__filllen);
        velo__bi += velo__filllen;
    }
    if (velo__slen > 0) {
        memcpy(velo__dst + velo__bi, velo__s, (size_t)velo__slen);
    }
    velo__bi += velo__slen;
    for (int64_t velo__k = velo__left; velo__k < velo__pad; velo__k++) {
        memcpy(velo__dst + velo__bi, velo__fill, (size_t)velo__filllen);
        velo__bi += velo__filllen;
    }
    return velo__bi;
}

/** `s.zfill(width)` is a right justify in `0`, the zeros going AFTER a leading
 *  sign. Write it to @p velo__dst (@ref velo_cgstr_span_just_len bytes with a
 *  one-byte fill). */
static inline int64_t
velo_cgstr_span_zfill_fill(char *velo__dst, const char *velo__s,
                           int64_t velo__slen, int64_t velo__pad)
{
    int64_t velo__sign =
        velo__slen > 0 && (velo__s[0] == '+' || velo__s[0] == '-') ? 1 : 0;
    int64_t velo__bi = 0;
    if (velo__sign == 1) {
        velo__dst[velo__bi++] = velo__s[0];
    }
    memset(velo__dst + velo__bi, '0', (size_t)velo__pad);
    velo__bi += velo__pad;
    if (velo__slen > velo__sign) {
        memcpy(velo__dst + velo__bi, velo__s + velo__sign,
               (size_t)(velo__slen - velo__sign));
    }
    return velo__bi + velo__slen - velo__sign;
}

/* --- join ----------------------------------------------------------------- */

/** How a join reads its k-th element's span: each backend's list holds its own
 *  string object, so the wrapper passes a getter over its list. */
typedef void (*velo_cgstr_span_elem_fn)(const void *velo__ctx, int64_t velo__k,
                                        const char **velo__bytes,
                                        int64_t *velo__len);

/** `sep.join(xs)`'s exact length over @p velo__n elements. */
static inline int64_t
velo_cgstr_span_join_len(int64_t velo__seplen, int64_t velo__n,
                         velo_cgstr_span_elem_fn velo__get,
                         const void *velo__ctx)
{
    int64_t velo__total = 0;
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        const char *velo__b = NULL;
        int64_t velo__l = 0;
        velo__get(velo__ctx, velo__k, &velo__b, &velo__l);
        if (velo__k > 0) {
            velo__total += velo__seplen;
        }
        velo__total += velo__l;
    }
    return velo__total;
}

/** Write `sep.join(xs)` to @p velo__dst (exactly
 *  @ref velo_cgstr_span_join_len bytes, no terminator). Returns the bytes
 *  written. */
static inline int64_t
velo_cgstr_span_join_fill(char *velo__dst, const char *velo__sep,
                          int64_t velo__seplen, int64_t velo__n,
                          velo_cgstr_span_elem_fn velo__get,
                          const void *velo__ctx)
{
    int64_t velo__off = 0;
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        const char *velo__b = NULL;
        int64_t velo__l = 0;
        if (velo__k > 0 && velo__seplen > 0) {
            memcpy(velo__dst + velo__off, velo__sep, (size_t)velo__seplen);
        }
        if (velo__k > 0) {
            velo__off += velo__seplen;
        }
        velo__get(velo__ctx, velo__k, &velo__b, &velo__l);
        if (velo__l > 0) {
            memcpy(velo__dst + velo__off, velo__b, (size_t)velo__l);
        }
        velo__off += velo__l;
    }
    return velo__off;
}

/* --- the split and splitlines scanners ------------------------------------
 *
 * Each call yields the next piece as `[*lo, *hi)` and returns true, or returns
 * false once every piece is out. A wrapper runs the scanner from `*pos = 0`
 * and turns the pieces into its own list (the VM counts with one pass and
 * fills with a second, so its list is sized exactly). */

/** `s.split(sep)`: the pieces between non-overlapping matches of @p velo__sep,
 *  INCLUDING empty ones, so a string with k matches yields k + 1 pieces (an
 *  empty @p velo__s yields one empty piece). @p velo__seplen must be > 0 --
 *  the empty-separator fault is each wrapper's. */
static inline bool
velo_cgstr_span_split_next(const char *velo__s, int64_t velo__len,
                           const char *velo__sep, int64_t velo__seplen,
                           int64_t *velo__pos, int64_t *velo__lo,
                           int64_t *velo__hi)
{
    if (*velo__pos > velo__len) {
        return false;
    }
    *velo__lo = *velo__pos;
    for (int64_t velo__i = *velo__pos; velo__i + velo__seplen <= velo__len;
         velo__i++) {
        if (memcmp(velo__s + velo__i, velo__sep, (size_t)velo__seplen) == 0) {
            *velo__hi = velo__i;
            *velo__pos = velo__i + velo__seplen;
            return true;
        }
    }
    *velo__hi = velo__len;
    *velo__pos = velo__len + 1; /* the last piece is out */
    return true;
}

/** `s.split(sep, limit)`'s scanner: @ref velo_cgstr_span_split_next, but after
 *  @p velo__limit separators have been taken (a negative limit never stops) the
 *  rest of the string is the last piece. @p velo__used counts the separators
 *  taken so far; start it at 0. */
static inline bool
velo_cgstr_span_split_next_n(const char *velo__s, int64_t velo__len,
                             const char *velo__sep, int64_t velo__seplen,
                             int64_t velo__limit, int64_t *velo__pos,
                             int64_t *velo__used, int64_t *velo__lo,
                             int64_t *velo__hi)
{
    if (*velo__pos > velo__len) {
        return false;
    }
    if (velo__limit >= 0 && *velo__used >= velo__limit) {
        *velo__lo = *velo__pos;
        *velo__hi = velo__len;
        *velo__pos = velo__len + 1;
        return true;
    }
    bool velo__found =
        velo_cgstr_span_split_next(velo__s, velo__len, velo__sep, velo__seplen,
                                   velo__pos, velo__lo, velo__hi);
    if (velo__found && *velo__pos <= velo__len) {
        (*velo__used)++;
    }
    return velo__found;
}

/** `s.rsplit(sep, limit)`'s scanner: the pieces RIGHT TO LEFT, scanning for
 *  separators from the right end (so overlapping separators pair up from the
 *  right, as Python's do). @p velo__end starts at the string's length and goes
 *  negative once the leftmost piece is out; @p velo__used starts at 0. */
static inline bool
velo_cgstr_span_rsplit_next(const char *velo__s, const char *velo__sep,
                            int64_t velo__seplen, int64_t velo__limit,
                            int64_t *velo__end, int64_t *velo__used,
                            int64_t *velo__lo, int64_t *velo__hi)
{
    if (*velo__end < 0) {
        return false;
    }
    *velo__hi = *velo__end;
    if (velo__limit < 0 || *velo__used < velo__limit) {
        for (int64_t velo__i = *velo__end - velo__seplen; velo__i >= 0;
             velo__i--) {
            if (memcmp(velo__s + velo__i, velo__sep, (size_t)velo__seplen) ==
                0) {
                *velo__lo = velo__i + velo__seplen;
                *velo__end = velo__i;
                (*velo__used)++;
                return true;
            }
        }
    }
    *velo__lo = 0;
    *velo__end = -1; /* the leftmost piece is out */
    return true;
}

/** `s.splitlines()`: a line ends at `\n`, `\r\n` or a lone `\r` (NOT `\v`,
 *  `\f` or the Unicode separators); there is no trailing empty piece after a
 *  final terminator, and an empty @p velo__s yields no piece. */
static inline bool
velo_cgstr_span_line_next(const char *velo__s, int64_t velo__len,
                          int64_t *velo__pos, int64_t *velo__lo,
                          int64_t *velo__hi)
{
    if (*velo__pos >= velo__len) {
        return false;
    }
    *velo__lo = *velo__pos;
    for (int64_t velo__i = *velo__pos; velo__i < velo__len; velo__i++) {
        if (velo__s[velo__i] == '\n' || velo__s[velo__i] == '\r') {
            *velo__hi = velo__i;
            bool velo__cr = velo__s[velo__i] == '\r';
            velo__i++;
            if (velo__cr && velo__i < velo__len && velo__s[velo__i] == '\n') {
                velo__i++;
            }
            *velo__pos = velo__i;
            return true;
        }
    }
    *velo__hi = velo__len;
    *velo__pos = velo__len;
    return true;
}

/* --- the numeric parse -----------------------------------------------------
 *
 * ONE core for `int(s)` / `float(s)` on both backends AND the checker's
 * compile-time verdict on a literal argument (typecheck_sig.c), so the three
 * cannot disagree on what parses. The grammar is Python's, ASCII-only and
 * without `_` separators (DEC-533-5 (a)):
 *   - ASCII whitespace (@ref velo_cg_cp_space) is stripped on BOTH sides;
 *   - int: an optional sign and one or more decimal digits;
 *   - float: an optional sign, then decimal digits with an optional `.` (at
 *     least one digit) and an optional exponent `e[sign]digits`, or one of
 *     `inf` / `infinity` / `nan` in any case; no hex float, no `nan(...)`;
 *   - the WHOLE span must match: an embedded NUL, or anything
 *     after the number but whitespace, is a parse failure;
 *   - an int that does not fit int64 fails; a float ERANGE counts only when
 *     the value is not representable at all (velo_lang_strtod_erange_ok: a
 *     subnormal parses).
 * The shape is checked HERE; strtoll/strtod only convert a span already
 * known to be in the grammar (so their own extensions -- hex floats,
 * `nan(chars)`, leading whitespace after a sign -- are unreachable). */

/** The result of a span parse. */
typedef enum velo_cgstr_parse {
    VELO_CGSTR_PARSE_OK,  /**< parsed; the out value is set */
    VELO_CGSTR_PARSE_BAD, /**< not a number (a ValueError to the caller) */
    VELO_CGSTR_PARSE_LONG /**< the span does not fit the caller's buffer; the
                               caller supplies a bigger one (and owns its OOM
                               report) and calls again */
} velo_cgstr_parse_t;

/** Run of decimal digits in `[*velo__i, velo__hi)`; advances @p *velo__i past
 *  it and returns how many it consumed. */
static inline int64_t
velo_cgstr_scan_digits(const char *velo__s, int64_t *velo__i, int64_t velo__hi)
{
    int64_t velo__start = *velo__i;
    while (*velo__i < velo__hi &&
           velo_cg_cp_digit((unsigned char)velo__s[*velo__i])) {
        (*velo__i)++;
    }
    return *velo__i - velo__start;
}

/** True when `[velo__lo, velo__hi)` spells @p velo__word (lowercase ASCII)
 *  in any case. */
static inline bool
velo_cgstr_span_is_word_ci(const char *velo__s, int64_t velo__lo,
                           int64_t velo__hi, const char *velo__word)
{
    int64_t velo__k = 0;
    for (; velo__lo + velo__k < velo__hi; velo__k++) {
        if (velo__word[velo__k] == '\0' ||
            velo_cg_cp_to_lower((unsigned char)velo__s[velo__lo + velo__k]) !=
                velo__word[velo__k]) {
            return false;
        }
    }
    return velo__word[velo__k] == '\0';
}

/** True when `[velo__lo, velo__hi)` is the int grammar: `[+-]?[0-9]+`. */
static inline bool
velo_cgstr_span_int_shape(const char *velo__s, int64_t velo__lo,
                          int64_t velo__hi)
{
    int64_t velo__i = velo__lo;
    if (velo__i < velo__hi &&
        (velo__s[velo__i] == '+' || velo__s[velo__i] == '-')) {
        velo__i++;
    }
    return velo_cgstr_scan_digits(velo__s, &velo__i, velo__hi) > 0 &&
           velo__i == velo__hi;
}

/** True when `[velo__lo, velo__hi)` is the float grammar (section
 *  comment). */
static inline bool
velo_cgstr_span_float_shape(const char *velo__s, int64_t velo__lo,
                            int64_t velo__hi)
{
    int64_t velo__i = velo__lo;
    if (velo__i < velo__hi &&
        (velo__s[velo__i] == '+' || velo__s[velo__i] == '-')) {
        velo__i++;
    }
    if (velo_cgstr_span_is_word_ci(velo__s, velo__i, velo__hi, "inf") ||
        velo_cgstr_span_is_word_ci(velo__s, velo__i, velo__hi, "infinity") ||
        velo_cgstr_span_is_word_ci(velo__s, velo__i, velo__hi, "nan")) {
        return true;
    }
    int64_t velo__digits = velo_cgstr_scan_digits(velo__s, &velo__i, velo__hi);
    if (velo__i < velo__hi && velo__s[velo__i] == '.') {
        velo__i++;
        velo__digits += velo_cgstr_scan_digits(velo__s, &velo__i, velo__hi);
    }
    if (velo__digits == 0) {
        return false;
    }
    if (velo__i < velo__hi &&
        (velo__s[velo__i] == 'e' || velo__s[velo__i] == 'E')) {
        velo__i++;
        if (velo__i < velo__hi &&
            (velo__s[velo__i] == '+' || velo__s[velo__i] == '-')) {
            velo__i++;
        }
        if (velo_cgstr_scan_digits(velo__s, &velo__i, velo__hi) == 0) {
            return false;
        }
    }
    return velo__i == velo__hi;
}

/** Parse the TERMINATED copy @p velo__cs (`velo__cs[velo__len] == '\0'`) as a
 *  base-10 int64. True and @p *velo__out on success; @p *velo__out is
 *  untouched on failure. */
static inline bool
velo_cgstr_cstr_parse_i64(const char *velo__cs, int64_t velo__len,
                          int64_t *velo__out)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    velo_cgstr_span_strip_bounds(velo__cs, velo__len, &velo__lo, &velo__hi);
    if (!velo_cgstr_span_int_shape(velo__cs, velo__lo, velo__hi)) {
        return false;
    }
    errno = 0;
    char *velo__end = NULL;
    long long velo__n = strtoll(velo__cs + velo__lo, &velo__end, 10);
    if (errno != 0 || velo__end != velo__cs + velo__hi) {
        return false;
    }
    *velo__out = (int64_t)velo__n;
    return true;
}

/** `int(s, base)` over the TERMINATED copy @p velo__cs: Python's rules without
 *  `_` separators. @p velo__base is 2..36, or 0 (the prefix decides: `0x`
 *  `0o` `0b`, else decimal with no leading zero but `0` itself); base 16, 8
 *  and 2 also accept their own prefix. Whitespace is stripped on both sides,
 *  an optional sign, at least one digit; the value must fit int64. False
 *  (a ValueError to the caller) on anything else, a bad base included. */
static inline bool
velo_cgstr_cstr_parse_i64_base(const char *velo__cs, int64_t velo__len,
                               int64_t velo__base, int64_t *velo__out)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    velo_cgstr_span_strip_bounds(velo__cs, velo__len, &velo__lo, &velo__hi);
    if ((velo__base != 0 && (velo__base < 2 || velo__base > 36)) ||
        velo__lo >= velo__hi) {
        return false;
    }
    bool velo__neg = false;
    int64_t velo__i = velo__lo;
    if (velo__cs[velo__i] == '+' || velo__cs[velo__i] == '-') {
        velo__neg = velo__cs[velo__i] == '-';
        velo__i++;
    }
    int64_t velo__b = velo__base;
    if (velo__i + 1 < velo__hi && velo__cs[velo__i] == '0') {
        char velo__p =
            velo_cg_cp_to_lower((unsigned char)velo__cs[velo__i + 1]);
        int64_t velo__pb = velo__p == 'x'   ? 16
                           : velo__p == 'o' ? 8
                           : velo__p == 'b' ? 2
                                            : 0;
        if (velo__pb != 0 && (velo__base == 0 || velo__base == velo__pb)) {
            velo__b = velo__pb;
            velo__i += 2;
        }
    }
    if (velo__b == 0) {
        velo__b = 10;
        /* base 0: a decimal with a leading zero is only "0", "00", ... */
        if (velo__i + 1 < velo__hi && velo__cs[velo__i] == '0') {
            for (int64_t velo__z = velo__i; velo__z < velo__hi; velo__z++) {
                if (velo__cs[velo__z] != '0') {
                    return false;
                }
            }
        }
    }
    if (velo__i >= velo__hi) {
        return false;
    }
    uint64_t velo__limit =
        velo__neg ? (uint64_t)1 << 63 : ((uint64_t)1 << 63) - 1;
    uint64_t velo__acc = 0;
    for (; velo__i < velo__hi; velo__i++) {
        unsigned char velo__c = (unsigned char)velo__cs[velo__i];
        int64_t velo__d =
            velo__c >= '0' && velo__c <= '9'   ? velo__c - '0'
            : velo__c >= 'a' && velo__c <= 'z' ? velo__c - 'a' + 10
            : velo__c >= 'A' && velo__c <= 'Z' ? velo__c - 'A' + 10
                                               : 99;
        if (velo__d >= velo__b ||
            velo__acc > (velo__limit - (uint64_t)velo__d) / (uint64_t)velo__b) {
            return false;
        }
        velo__acc = velo__acc * (uint64_t)velo__b + (uint64_t)velo__d;
    }
    *velo__out = velo__neg ? (int64_t)(0 - velo__acc) : (int64_t)velo__acc;
    return true;
}

/** Parse the TERMINATED copy @p velo__cs as a double (see the section
 *  comment for the grammar and the ERANGE rule). */
static inline bool
velo_cgstr_cstr_parse_f64(const char *velo__cs, int64_t velo__len,
                          double *velo__out)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    velo_cgstr_span_strip_bounds(velo__cs, velo__len, &velo__lo, &velo__hi);
    if (!velo_cgstr_span_float_shape(velo__cs, velo__lo, velo__hi)) {
        return false;
    }
    errno = 0;
    char *velo__end = NULL;
    double velo__d = strtod(velo__cs + velo__lo, &velo__end);
    if (velo__end != velo__cs + velo__hi ||
        (errno != 0 && !velo_lang_strtod_erange_ok(velo__d))) {
        return false;
    }
    *velo__out = velo__d;
    return true;
}

/** Copy the span into @p velo__buf (@p velo__cap bytes) and terminate it;
 *  false when it does not fit. */
static inline bool
velo_cgstr_span_terminate(const char *velo__s, int64_t velo__len,
                          char *velo__buf, size_t velo__cap)
{
    if (velo__len < 0 || (uint64_t)velo__len >= (uint64_t)velo__cap) {
        return false;
    }
    if (velo__len > 0) {
        memcpy(velo__buf, velo__s, (size_t)velo__len);
    }
    velo__buf[velo__len] = '\0';
    return true;
}

/** `int(s)` over a span, through the caller's buffer @p velo__buf of
 *  @p velo__cap bytes (it needs `len + 1`). */
static inline velo_cgstr_parse_t
velo_cgstr_span_parse_i64(const char *velo__s, int64_t velo__len,
                          char *velo__buf, size_t velo__cap, int64_t *velo__out)
{
    if (!velo_cgstr_span_terminate(velo__s, velo__len, velo__buf, velo__cap)) {
        return VELO_CGSTR_PARSE_LONG;
    }
    return velo_cgstr_cstr_parse_i64(velo__buf, velo__len, velo__out)
               ? VELO_CGSTR_PARSE_OK
               : VELO_CGSTR_PARSE_BAD;
}

/** `int(s, base)` over a span: as @ref velo_cgstr_span_parse_i64. */
static inline velo_cgstr_parse_t
velo_cgstr_span_parse_i64_base(const char *velo__s, int64_t velo__len,
                               int64_t velo__base, char *velo__buf,
                               size_t velo__cap, int64_t *velo__out)
{
    if (!velo_cgstr_span_terminate(velo__s, velo__len, velo__buf, velo__cap)) {
        return VELO_CGSTR_PARSE_LONG;
    }
    return velo_cgstr_cstr_parse_i64_base(velo__buf, velo__len, velo__base,
                                          velo__out)
               ? VELO_CGSTR_PARSE_OK
               : VELO_CGSTR_PARSE_BAD;
}

/** `float(s)` over a span: as @ref velo_cgstr_span_parse_i64. */
static inline velo_cgstr_parse_t
velo_cgstr_span_parse_f64(const char *velo__s, int64_t velo__len,
                          char *velo__buf, size_t velo__cap, double *velo__out)
{
    if (!velo_cgstr_span_terminate(velo__s, velo__len, velo__buf, velo__cap)) {
        return VELO_CGSTR_PARSE_LONG;
    }
    return velo_cgstr_cstr_parse_f64(velo__buf, velo__len, velo__out)
               ? VELO_CGSTR_PARSE_OK
               : VELO_CGSTR_PARSE_BAD;
}

#endif /* VELO_LANG_CGSTR_H */
