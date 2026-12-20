/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/syslang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h" /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/os_env.h"
#include "velo/profile.h" /* the run profile's word */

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

/* @p text as a velo str minted in @p arena. */
static struct velo_cgstr *
mint(velo_arena_t *arena, const char *text)
{
    velo_cgstr out = {text, (int64_t)strlen(text)};
    return velo_cgstr_dup(arena, &out);
}

bool
velo_syslang_has_library_bytes(const char *spec, size_t len)
{
    char *key = span_dup(spec, len);
    if (key == NULL) {
        return false;
    }
    bool found = velo_os_has_library(key) != 0;
    free(key);
    return found;
}

struct velo_cgstr *
velo_syslang_argv(velo_arena_t *velo__arena, int64_t i)
{
    return mint(velo__arena, velo_os_argv(i));
}

bool
velo_syslang_has_library(struct velo_cgstr *spec)
{
    return velo_syslang_has_library_bytes(str_bytes(spec), str_len(spec));
}

struct velo_cgstr *
velo_syslang_profile(velo_arena_t *velo__arena)
{
    return mint(velo__arena, velo_profile_name(velo_profile_current()));
}
