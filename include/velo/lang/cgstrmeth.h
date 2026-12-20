/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgstrmeth.h
 * @brief The emitted C's Python str methods beyond cgobj.h's core set
 *        (strip with a character set, lstrip, rstrip, removeprefix,
 *        removesuffix, title, capitalize, swapcase, islower, isupper, rfind,
 *        count, index, rindex, find from an offset, replace with a count,
 *        ljust, rjust, center, zfill, split/rsplit with a maxsplit):
 *        arena-level wrappers over the span core in cgstr.h, which the VM's
 *        natives (native.c) call too.
 *
 * cgobj.h includes this header at its end, so every program that has
 * cgobj.h's strings has these too.
 */

#ifndef VELO_LANG_CGSTRMETH_H
#define VELO_LANG_CGSTRMETH_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"         /* velo_arena_t */
#include "velo/lang/cgobj.h"    /* velo_cgstr, velo_cgalloc, velo_cgstr_wrap */
#include "velo/lang/cgrt.h"     /* velo_cgfault_kind */
#include "velo/lang/cgstr.h"    /* the span core these wrap */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_SUBSTRING_NOT_FOUND */
#include "velo/lang/utf8.h"     /* velo_utf8_encode (a char fill) */
#include "velo/types.h"         /* velo_error_code_t */

/* A copy of the @p velo__n bytes at @p velo__src, a buffer the caller does
 * not keep (a child fault's carried text). */
static inline velo_cgstr *
velo_cgstr_copy_bytes(velo_arena_t *velo__arena, const char *velo__src,
                      int64_t velo__n)
{
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    memcpy(velo__buf, velo__src, (size_t)velo__n);
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}
/* A copy of bytes [lo, hi) of @p velo__s: the trim, removeprefix and
 * removesuffix results. */
static inline velo_cgstr *
velo_cgstr_copy_range(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                      int64_t velo__lo, int64_t velo__hi)
{
    return velo_cgstr_copy_bytes(velo__arena, velo__s->velo__bytes + velo__lo,
                                 velo__hi - velo__lo);
}
static inline velo_cgstr *
velo_cgstr_trim(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                velo_cgstr *velo__chars, bool velo__left, bool velo__right)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    velo_cgstr_span_trim_bounds(
        velo__s->velo__bytes, velo__s->velo__len,
        velo__chars == NULL ? NULL : velo__chars->velo__bytes,
        velo__chars == NULL ? 0 : velo__chars->velo__len, velo__left,
        velo__right, &velo__lo, &velo__hi);
    return velo_cgstr_copy_range(velo__arena, velo__s, velo__lo, velo__hi);
}
static inline velo_cgstr *
velo_cgstr_strip_chars(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                       velo_cgstr *velo__chars)
{
    return velo_cgstr_trim(velo__arena, velo__s, velo__chars, true, true);
}
static inline velo_cgstr *
velo_cgstr_lstrip(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    return velo_cgstr_trim(velo__arena, velo__s, NULL, true, false);
}
static inline velo_cgstr *
velo_cgstr_lstrip_chars(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                        velo_cgstr *velo__chars)
{
    return velo_cgstr_trim(velo__arena, velo__s, velo__chars, true, false);
}
static inline velo_cgstr *
velo_cgstr_rstrip(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    return velo_cgstr_trim(velo__arena, velo__s, NULL, false, true);
}
static inline velo_cgstr *
velo_cgstr_rstrip_chars(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                        velo_cgstr *velo__chars)
{
    return velo_cgstr_trim(velo__arena, velo__s, velo__chars, false, true);
}
static inline velo_cgstr *
velo_cgstr_removeprefix(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                        velo_cgstr *velo__p)
{
    bool velo__cut =
        velo_cgstr_span_startswith(velo__s->velo__bytes, velo__s->velo__len,
                                   velo__p->velo__bytes, velo__p->velo__len);
    return velo_cgstr_copy_range(velo__arena, velo__s,
                                 velo__cut ? velo__p->velo__len : 0,
                                 velo__s->velo__len);
}
static inline velo_cgstr *
velo_cgstr_removesuffix(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                        velo_cgstr *velo__p)
{
    bool velo__cut =
        velo_cgstr_span_endswith(velo__s->velo__bytes, velo__s->velo__len,
                                 velo__p->velo__bytes, velo__p->velo__len);
    return velo_cgstr_copy_range(velo__arena, velo__s, 0,
                                 velo__cut
                                     ? velo__s->velo__len - velo__p->velo__len
                                     : velo__s->velo__len);
}
/* title / capitalize / swapcase: the span core's same-length case maps
 * (cgstr.h), one buffer each. */
static inline velo_cgstr *
velo_cgstr_case_map(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                    void (*velo__map)(char *, const char *, int64_t))
{
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__s->velo__len + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo__map(velo__buf, velo__s->velo__bytes, velo__s->velo__len);
    velo__buf[velo__s->velo__len] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__s->velo__len);
}
static inline velo_cgstr *
velo_cgstr_title(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    return velo_cgstr_case_map(velo__arena, velo__s, velo_cgstr_span_title);
}
static inline velo_cgstr *
velo_cgstr_capitalize(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    return velo_cgstr_case_map(velo__arena, velo__s,
                               velo_cgstr_span_capitalize);
}
static inline velo_cgstr *
velo_cgstr_swapcase(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    return velo_cgstr_case_map(velo__arena, velo__s, velo_cgstr_span_swapcase);
}
static inline bool
velo_cgstr_islower(velo_cgstr *velo__s)
{
    return velo_cgstr_span_is_cased(velo__s->velo__bytes, velo__s->velo__len,
                                    false);
}
static inline bool
velo_cgstr_isupper(velo_cgstr *velo__s)
{
    return velo_cgstr_span_is_cased(velo__s->velo__bytes, velo__s->velo__len,
                                    true);
}
static inline int64_t
velo_cgstr_rfind(velo_cgstr *velo__s, velo_cgstr *velo__sub)
{
    return velo_cgstr_span_rfind(velo__s->velo__bytes, velo__s->velo__len,
                                 velo__sub->velo__bytes, velo__sub->velo__len);
}
static inline int64_t
velo_cgstr_count(velo_cgstr *velo__s, velo_cgstr *velo__sub)
{
    return velo_cgstr_span_count(velo__s->velo__bytes, velo__s->velo__len,
                                 velo__sub->velo__bytes, velo__sub->velo__len);
}
/* index / rindex: find / rfind that FAULT on a miss (Python's ValueError). The
 * latched fault edge never lets the program read the returned -1. */
static inline int64_t
velo_cgstr_index_or_fault(int64_t velo__at, velo_error_code_t *velo__err)
{
    if (velo__at < 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SUBSTRING_NOT_FOUND);
    }
    return velo__at;
}
static inline int64_t
velo_cgstr_index(velo_cgstr *velo__s, velo_cgstr *velo__sub,
                 velo_error_code_t *velo__err)
{
    return velo_cgstr_index_or_fault(velo_cgstr_find(velo__s, velo__sub),
                                     velo__err);
}
static inline int64_t
velo_cgstr_rindex(velo_cgstr *velo__s, velo_cgstr *velo__sub,
                  velo_error_code_t *velo__err)
{
    return velo_cgstr_index_or_fault(velo_cgstr_rfind(velo__s, velo__sub),
                                     velo__err);
}

/* s.find(sub, start): the span core's find over the tail (negative start
 * counts from the end). */
static inline int64_t
velo_cgstr_find_from(velo_cgstr *velo__s, velo_cgstr *velo__sub,
                     int64_t velo__start)
{
    return velo_cgstr_span_find_from(velo__s->velo__bytes, velo__s->velo__len,
                                     velo__sub->velo__bytes,
                                     velo__sub->velo__len, velo__start);
}

/* The result of a justify or zfill past VELO_LANG_REPEAT_MAX_LEN takes the
 * allocation failure's own edge, as velo_cgstr_repeat does. */
static inline velo_cgstr *
velo_cgstr_just_oom(void)
{
    if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) {
        velo_cgalloc_die();
    }
    return &velo_cg_oom_str;
}

/* s.ljust/rjust/center(width, fill): @p velo__fill must be one character (a
 * fault otherwise); NULL is the default " ". */
static inline velo_cgstr *
velo_cgstr_justify_bytes(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                         int64_t velo__width, const char *velo__fb,
                         int64_t velo__fl, velo_cgstr_just_t velo__how,
                         velo_error_code_t *velo__err)
{
    if (velo_cgstr_span_nchars(velo__fb, velo__fl) != 1) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_FILL_NOT_ONE_CHAR);
        return velo__s;
    }
    int64_t velo__pad = velo_cgstr_span_pad(
        velo_cgstr_span_nchars(velo__s->velo__bytes, velo__s->velo__len),
        velo__width);
    int64_t velo__n =
        velo_cgstr_span_just_len(velo__s->velo__len, velo__pad, velo__fl);
    if (velo__n < 0) {
        return velo_cgstr_just_oom();
    }
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    (void)velo_cgstr_span_just_fill(velo__buf, velo__s->velo__bytes,
                                    velo__s->velo__len, velo__pad, velo__fb,
                                    velo__fl, velo__how, velo__width);
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}
static inline velo_cgstr *
velo_cgstr_justify(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                   int64_t velo__width, velo_cgstr *velo__fill,
                   velo_cgstr_just_t velo__how, velo_error_code_t *velo__err)
{
    return velo_cgstr_justify_bytes(
        velo__arena, velo__s, velo__width,
        velo__fill == NULL ? " " : velo__fill->velo__bytes,
        velo__fill == NULL ? 1 : velo__fill->velo__len, velo__how, velo__err);
}
/* The fill given as a `char` (a code point): always one character. */
static inline velo_cgstr *
velo_cgstr_justify_char(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                        int64_t velo__width, int64_t velo__cp,
                        velo_cgstr_just_t velo__how)
{
    char velo__fb[4];
    int velo__fl = velo_utf8_encode(velo__cp, velo__fb);
    velo_error_code_t velo__none = VELO_SUCCESS;
    return velo_cgstr_justify_bytes(velo__arena, velo__s, velo__width, velo__fb,
                                    velo__fl, velo__how, &velo__none);
}
static inline velo_cgstr *
velo_cgstr_ljust_char(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                      int64_t velo__w, int64_t velo__cp)
{
    return velo_cgstr_justify_char(velo__arena, velo__s, velo__w, velo__cp,
                                   VELO_CGSTR_JUST_LEFT);
}
static inline velo_cgstr *
velo_cgstr_rjust_char(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                      int64_t velo__w, int64_t velo__cp)
{
    return velo_cgstr_justify_char(velo__arena, velo__s, velo__w, velo__cp,
                                   VELO_CGSTR_JUST_RIGHT);
}
static inline velo_cgstr *
velo_cgstr_center_char(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                       int64_t velo__w, int64_t velo__cp)
{
    return velo_cgstr_justify_char(velo__arena, velo__s, velo__w, velo__cp,
                                   VELO_CGSTR_JUST_CENTER);
}
static inline velo_cgstr *
velo_cgstr_ljust(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                 int64_t velo__w, velo_error_code_t *velo__err)
{
    return velo_cgstr_justify(velo__arena, velo__s, velo__w, NULL,
                              VELO_CGSTR_JUST_LEFT, velo__err);
}
static inline velo_cgstr *
velo_cgstr_ljust_fill(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                      int64_t velo__w, velo_cgstr *velo__f,
                      velo_error_code_t *velo__err)
{
    return velo_cgstr_justify(velo__arena, velo__s, velo__w, velo__f,
                              VELO_CGSTR_JUST_LEFT, velo__err);
}
static inline velo_cgstr *
velo_cgstr_rjust(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                 int64_t velo__w, velo_error_code_t *velo__err)
{
    return velo_cgstr_justify(velo__arena, velo__s, velo__w, NULL,
                              VELO_CGSTR_JUST_RIGHT, velo__err);
}
static inline velo_cgstr *
velo_cgstr_rjust_fill(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                      int64_t velo__w, velo_cgstr *velo__f,
                      velo_error_code_t *velo__err)
{
    return velo_cgstr_justify(velo__arena, velo__s, velo__w, velo__f,
                              VELO_CGSTR_JUST_RIGHT, velo__err);
}
static inline velo_cgstr *
velo_cgstr_center(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                  int64_t velo__w, velo_error_code_t *velo__err)
{
    return velo_cgstr_justify(velo__arena, velo__s, velo__w, NULL,
                              VELO_CGSTR_JUST_CENTER, velo__err);
}
static inline velo_cgstr *
velo_cgstr_center_fill(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                       int64_t velo__w, velo_cgstr *velo__f,
                       velo_error_code_t *velo__err)
{
    return velo_cgstr_justify(velo__arena, velo__s, velo__w, velo__f,
                              VELO_CGSTR_JUST_CENTER, velo__err);
}

/* s.zfill(width): zeros after a leading sign. A width past the length cap
 * faults out of memory (velo_cgstr_just_oom). */
static inline velo_cgstr *
velo_cgstr_zfill(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                 int64_t velo__width)
{
    int64_t velo__pad = velo_cgstr_span_pad(
        velo_cgstr_span_nchars(velo__s->velo__bytes, velo__s->velo__len),
        velo__width);
    int64_t velo__n =
        velo_cgstr_span_just_len(velo__s->velo__len, velo__pad, 1);
    if (velo__n < 0) {
        return velo_cgstr_just_oom();
    }
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    (void)velo_cgstr_span_zfill_fill(velo__buf, velo__s->velo__bytes,
                                     velo__s->velo__len, velo__pad);
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}

/* s.replace(o, w[, count]): the span core's count + fill pair (cgstr.h); a
 * negative count replaces every match. An empty o
 * FAULTS (DEC-533-7 (c), split()'s rule; nat_replace is the VM twin; a
 * literal `""` is a compile error) and returns s itself, which the latched
 * fault edge never lets the program read. */
static inline velo_cgstr *
velo_cgstr_replace_n(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                     velo_cgstr *velo__o, velo_cgstr *velo__w,
                     int64_t velo__limit, velo_error_code_t *velo__err)
{
    if (velo__o->velo__len == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_REPLACE_EMPTY_OLD);
        return velo__s;
    }
    int64_t velo__count = velo_cgstr_span_replace_count(
        velo__s->velo__bytes, velo__s->velo__len, velo__o->velo__bytes,
        velo__o->velo__len, velo__limit);
    int64_t velo__rlen =
        velo_cgstr_span_replace_len(velo__s->velo__len, velo__o->velo__len,
                                    velo__w->velo__len, velo__count);
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__rlen + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    (void)velo_cgstr_span_replace_fill(velo__buf, velo__s->velo__bytes,
                                       velo__s->velo__len, velo__o->velo__bytes,
                                       velo__o->velo__len, velo__w->velo__bytes,
                                       velo__w->velo__len, velo__limit);
    velo__buf[velo__rlen] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__rlen);
}
/* s.replace(o, w): replace_n with every match. */
static inline velo_cgstr *
velo_cgstr_replace(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                   velo_cgstr *velo__o, velo_cgstr *velo__w,
                   velo_error_code_t *velo__err)
{
    return velo_cgstr_replace_n(velo__arena, velo__s, velo__o, velo__w, -1,
                                velo__err);
}

/* s.split(sep, limit) / s.rsplit(sep, limit): velo_cg_split with at most
 * @p velo__limit separators taken (negative: all), from the right for
 * @p velo__rev; the pieces stay in string order. The scanners are the span
 * core's, the ones velo_lang_build_split_n runs. */
static inline velo_list_i64 *
velo_cg_split_n(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                velo_cgstr *velo__sep, int64_t velo__limit, bool velo__rev,
                velo_error_code_t *velo__err)
{
    velo_list_i64 *velo__out =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    if (velo__sep->velo__len == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SPLIT_EMPTY_SEP);
        return velo__out;
    }
    int64_t velo__pos = velo__rev ? velo__s->velo__len : 0;
    int64_t velo__used = 0;
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    for (;;) {
        bool velo__more =
            velo__rev
                ? velo_cgstr_span_rsplit_next(
                      velo__s->velo__bytes, velo__sep->velo__bytes,
                      velo__sep->velo__len, velo__limit, &velo__pos,
                      &velo__used, &velo__lo, &velo__hi)
                : velo_cgstr_span_split_next_n(
                      velo__s->velo__bytes, velo__s->velo__len,
                      velo__sep->velo__bytes, velo__sep->velo__len, velo__limit,
                      &velo__pos, &velo__used, &velo__lo, &velo__hi);
        if (!velo__more) {
            break;
        }
        velo_cglist_i64_append(velo__arena, velo__out,
                               (int64_t)velo_cgstr_lit(
                                   velo__arena, velo__s->velo__bytes + velo__lo,
                                   velo__hi - velo__lo));
    }
    if (velo__rev) { /* the pieces came out right to left */
        for (int64_t velo__a = 0, velo__b = velo__out->velo__len - 1;
             velo__a < velo__b; velo__a++, velo__b--) {
            int64_t velo__t = velo__out->velo__items[velo__a];
            velo__out->velo__items[velo__a] = velo__out->velo__items[velo__b];
            velo__out->velo__items[velo__b] = velo__t;
        }
    }
    return velo__out;
}
#endif /* VELO_LANG_CGSTRMETH_H */
