/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/subprocesslang.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h" /* velo_cgstr's layout */
#include "velo/subprocess.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* @p len bytes of @p s as a C string, malloc'd; NULL out of memory. */
static char *
span_copy(const char *s, size_t len)
{
    char *copy = malloc(len + 1);
    if (copy != NULL) {
        if (len > 0) {
            memcpy(copy, s, len);
        }
        copy[len] = '\0';
    }
    return copy;
}

/* A velo string's bytes and length; "" for a NULL one. */
static const char *
cgstr_bytes(const struct velo_cgstr *s, size_t *len)
{
    if (s == NULL || s->velo__bytes == NULL) {
        *len = 0;
        return "";
    }
    *len = (size_t)s->velo__len;
    return s->velo__bytes;
}

int64_t
velo_subprocesslang_arg_bytes(int64_t id, const char *arg, size_t len)
{
    char *copy = span_copy(arg, len);
    if (copy == NULL) {
        return ENOMEM;
    }
    int64_t rc = velo_subprocess_arg(id, copy);
    free(copy);
    return rc;
}

int64_t
velo_subprocesslang_cwd_bytes(int64_t id, const char *path, size_t len)
{
    char *copy = span_copy(path, len);
    if (copy == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    int64_t rc = velo_subprocess_cwd(id, copy);
    free(copy);
    return rc;
}

int64_t
velo_subprocesslang_cwd(int64_t id, struct velo_cgstr *path)
{
    size_t len;
    const char *bytes = cgstr_bytes(path, &len);
    return velo_subprocesslang_cwd_bytes(id, bytes, len);
}

int64_t
velo_subprocesslang_setenv_bytes(int64_t id, const char *name, size_t name_len,
                                 const char *value, size_t value_len)
{
    char *n = span_copy(name, name_len);
    char *v = n != NULL ? span_copy(value, value_len) : NULL;
    int64_t rc = v != NULL ? velo_subprocess_setenv(id, n, v) : ENOMEM;
    free(n);
    free(v);
    return rc;
}

int64_t
velo_subprocesslang_setenv(int64_t id, struct velo_cgstr *name,
                           struct velo_cgstr *value)
{
    size_t nl;
    size_t vl;
    const char *n = cgstr_bytes(name, &nl);
    const char *v = cgstr_bytes(value, &vl);
    return velo_subprocesslang_setenv_bytes(id, n, nl, v, vl);
}

int64_t
velo_subprocesslang_unsetenv_bytes(int64_t id, const char *name, size_t len)
{
    char *copy = span_copy(name, len);
    if (copy == NULL) {
        return ENOMEM;
    }
    int64_t rc = velo_subprocess_unsetenv(id, copy);
    free(copy);
    return rc;
}

int64_t
velo_subprocesslang_unsetenv(int64_t id, struct velo_cgstr *name)
{
    size_t len;
    const char *bytes = cgstr_bytes(name, &len);
    return velo_subprocesslang_unsetenv_bytes(id, bytes, len);
}

int64_t
velo_subprocesslang_arg(int64_t id, struct velo_cgstr *arg)
{
    size_t len;
    const char *bytes = cgstr_bytes(arg, &len);
    return velo_subprocesslang_arg_bytes(id, bytes, len);
}
