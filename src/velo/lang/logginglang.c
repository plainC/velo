/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/logginglang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h" /* velo_cgstr's layout, velo_cgstr_dup */
#include "velo/utils/log.h"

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

bool
velo_logginglang_enabled(int64_t level)
{
    return velo_logging_enabled(level);
}

bool
velo_logginglang_enabled_for(int64_t level, struct velo_cgstr *name)
{
    return velo_logging_enabled_for(level, str_bytes(name), str_len(name));
}

void
velo_logginglang_set_level(int64_t level, struct velo_cgstr *name)
{
    (void)velo_logging_set_level(str_bytes(name), str_len(name), level);
}

int64_t
velo_logginglang_level(struct velo_cgstr *name)
{
    return velo_logging_level(str_bytes(name), str_len(name));
}

void
velo_logginglang_record(int64_t level, struct velo_cgstr *name,
                        struct velo_cgstr *msg)
{
    velo_logging_record(level, str_bytes(name), str_len(name), str_bytes(msg),
                        str_len(msg));
}

void
velo_logginglang_configure_bytes(int64_t level, const char *format,
                                 size_t format_len, const char *datefmt,
                                 size_t datefmt_len, const char *filename,
                                 size_t filename_len, const char *filemode,
                                 size_t filemode_len, int64_t max_message,
                                 bool force, char *why, size_t why_cap)
{
    why[0] = '\0';
    char *f = span_dup(format, format_len);
    char *d = span_dup(datefmt, datefmt_len);
    char *p = span_dup(filename, filename_len);
    char *m = span_dup(filemode, filemode_len);
    if (f == NULL || d == NULL || p == NULL || m == NULL) {
        (void)snprintf(why, why_cap, "out of memory");
    } else if (!velo_logging_configure(level, f, d, p, m, max_message, force,
                                       why, why_cap) &&
               why[0] == '\0') {
        (void)snprintf(why, why_cap, "configuration failed");
    }
    free(f);
    free(d);
    free(p);
    free(m);
}

static struct velo_cgstr *
configure(velo_arena_t *arena, int64_t level, struct velo_cgstr *format,
          struct velo_cgstr *datefmt, struct velo_cgstr *filename,
          struct velo_cgstr *filemode, int64_t max_message, bool force)
{
    char why[512];
    velo_logginglang_configure_bytes(level, str_bytes(format), str_len(format),
                                     str_bytes(datefmt), str_len(datefmt),
                                     str_bytes(filename), str_len(filename),
                                     str_bytes(filemode), str_len(filemode),
                                     max_message, force, why, sizeof why);
    velo_cgstr out = {why, (int64_t)strlen(why)};
    return velo_cgstr_dup(arena, &out);
}

struct velo_cgstr *
velo_logginglang_configure(velo_arena_t *velo__arena, int64_t level,
                           struct velo_cgstr *format,
                           struct velo_cgstr *datefmt,
                           struct velo_cgstr *filename,
                           struct velo_cgstr *filemode, int64_t max_message)
{
    return configure(velo__arena, level, format, datefmt, filename, filemode,
                     max_message, false);
}

struct velo_cgstr *
velo_logginglang_configure_force(velo_arena_t *velo__arena, int64_t level,
                                 struct velo_cgstr *format,
                                 struct velo_cgstr *datefmt,
                                 struct velo_cgstr *filename,
                                 struct velo_cgstr *filemode,
                                 int64_t max_message)
{
    return configure(velo__arena, level, format, datefmt, filename, filemode,
                     max_message, true);
}
