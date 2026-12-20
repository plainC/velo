/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/tzlang.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h" /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/tz.h"

/* A NUL-terminated heap copy of a span; NULL when out of memory. */
static char *
span_dup(const char *bytes, size_t len)
{
    char *s = malloc(len + 1);
    if (s != NULL) {
        if (len > 0) {
            memcpy(s, bytes, len);
        }
        s[len] = '\0';
    }
    return s;
}

static const char *
str_bytes(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? s->velo__bytes : "";
}

static size_t
str_len(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? (size_t)s->velo__len : 0;
}

int64_t
velo_tzlang_offset_bytes(const char *zone, size_t len, int64_t utc_seconds)
{
    char *name = span_dup(zone, len);
    if (name == NULL) {
        return VELO_TZ_UNKNOWN;
    }
    int64_t off = velo_tz_offset(name, utc_seconds);
    free(name);
    return off;
}

const char *
velo_tzlang_abbr_bytes(const char *zone, size_t len, int64_t utc_seconds)
{
    char *name = span_dup(zone, len);
    if (name == NULL) {
        return "";
    }
    const char *abbr = velo_tz_abbr(name, utc_seconds);
    free(name);
    return abbr;
}

int64_t
velo_tzlang_offset(struct velo_cgstr *zone, int64_t utc_seconds)
{
    return velo_tzlang_offset_bytes(str_bytes(zone), str_len(zone),
                                    utc_seconds);
}

struct velo_cgstr *
velo_tzlang_abbr(velo_arena_t *velo__arena, struct velo_cgstr *zone,
                 int64_t utc_seconds)
{
    const char *abbr =
        velo_tzlang_abbr_bytes(str_bytes(zone), str_len(zone), utc_seconds);
    velo_cgstr out = {(char *)abbr, (int64_t)strlen(abbr)};
    return velo_cgstr_dup(velo__arena, &out);
}
