/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file zliblang.c
 * @brief The `zlib` module's rows for the emitted C, and the span forms the
 *        VM's rows share (velo/lang/zliblang.h).
 */
#include "velo/lang/zliblang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/formats/zlib.h"
#include "velo/lang/cgarray.h" /* velo_cgarray's layout */
#include "velo/lang/cgobj.h"   /* velo_cgstr_dup */

/* A state array's storage, or NULL (with @p *cap 0) when it is not one span
 * of bytes. */
static void *
state_span(struct velo_cgarray *st, size_t *cap)
{
    *cap = 0;
    if (st == NULL || st->velo__data == NULL || st->velo__ndim != 1 ||
        st->velo__strides[0] != 1 || st->velo__count <= 0) {
        return NULL;
    }
    *cap = (size_t)st->velo__count;
    return st->velo__data + st->velo__off;
}

static const char *
cgstr_bytes(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? s->velo__bytes : "";
}

static size_t
cgstr_len(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? (size_t)s->velo__len : 0;
}

/* A malloc'd span minted into @p arena ("" for NULL); frees it. */
static struct velo_cgstr *
mint_owned(velo_arena_t *arena, unsigned char *bytes, size_t len)
{
    velo_cgstr view = {bytes != NULL ? (const char *)bytes : "",
                       bytes != NULL ? (int64_t)len : 0};
    struct velo_cgstr *out = velo_cgstr_dup(arena, &view);
    free(bytes);
    return out;
}

int64_t
velo_zliblang_state_bytes(int64_t kind, int64_t window_bits, int64_t mem_level)
{
    return (int64_t)velo_zlib_state_bytes(kind, window_bits, mem_level);
}

int64_t
velo_zliblang_setup_deflate(struct velo_cgarray *st, int64_t level,
                            int64_t format, int64_t window_bits,
                            int64_t mem_level)
{
    size_t cap;
    void *p = state_span(st, &cap);
    if (p == NULL) {
        return VELO_ZLIB_MISUSE_STATE;
    }
    return velo_zlib_setup_deflate(p, cap, level, format, window_bits,
                                   mem_level);
}

int64_t
velo_zliblang_setup_inflate(struct velo_cgarray *st, int64_t format,
                            int64_t window_bits, int64_t max_output,
                            int64_t max_ratio, int64_t multi_member)
{
    size_t cap;
    void *p = state_span(st, &cap);
    if (p == NULL) {
        return VELO_ZLIB_MISUSE_STATE;
    }
    return velo_zlib_setup_inflate(p, cap, format, window_bits, max_output,
                                   max_ratio, multi_member != 0);
}

unsigned char *
velo_zliblang_deflate_bytes(void *st, size_t cap, const char *in, size_t in_len,
                            int64_t mode, size_t *out_len)
{
    unsigned char *out = NULL;
    *out_len = 0;
    (void)velo_zlib_deflate(st, cap, (const unsigned char *)in, in_len, mode,
                            &out, out_len);
    return out;
}

unsigned char *
velo_zliblang_inflate_bytes(void *st, size_t cap, const char *in, size_t in_len,
                            int64_t pos, int64_t at_end, int64_t limit,
                            size_t *out_len)
{
    unsigned char *out = NULL;
    *out_len = 0;
    size_t from = pos <= 0 ? 0 : (uint64_t)pos >= in_len ? in_len : (size_t)pos;
    (void)velo_zlib_inflate(st, cap, (const unsigned char *)in + from,
                            in_len - from, at_end != 0,
                            limit > 0 ? (size_t)limit : 0, &out, out_len);
    return out;
}

struct velo_cgstr *
velo_zliblang_deflate(velo_arena_t *velo__arena, struct velo_cgarray *st,
                      struct velo_cgstr *chunk, int64_t mode)
{
    size_t cap;
    void *p = state_span(st, &cap);
    size_t len = 0;
    unsigned char *out = velo_zliblang_deflate_bytes(
        p, cap, cgstr_bytes(chunk), cgstr_len(chunk), mode, &len);
    return mint_owned(velo__arena, out, len);
}

struct velo_cgstr *
velo_zliblang_inflate(velo_arena_t *velo__arena, struct velo_cgarray *st,
                      struct velo_cgstr *input, int64_t pos, int64_t at_end,
                      int64_t limit)
{
    size_t cap;
    void *p = state_span(st, &cap);
    size_t len = 0;
    unsigned char *out = velo_zliblang_inflate_bytes(
        p, cap, cgstr_bytes(input), cgstr_len(input), pos, at_end, limit, &len);
    return mint_owned(velo__arena, out, len);
}

int64_t
velo_zliblang_info(struct velo_cgarray *st, int64_t which)
{
    size_t cap;
    void *p = state_span(st, &cap);
    return velo_zlib_info(p, cap, which);
}

struct velo_cgstr *
velo_zliblang_message(velo_arena_t *velo__arena, struct velo_cgarray *st)
{
    size_t cap;
    void *p = state_span(st, &cap);
    const char *m = velo_zlib_message(p, cap);
    velo_cgstr view = {m, (int64_t)strlen(m)};
    return velo_cgstr_dup(velo__arena, &view);
}

int64_t
velo_zliblang_crc32(struct velo_cgstr *data, int64_t start)
{
    return (int64_t)velo_zlib_crc32((uint32_t)start,
                                    (const unsigned char *)cgstr_bytes(data),
                                    cgstr_len(data));
}

int64_t
velo_zliblang_adler32(struct velo_cgstr *data, int64_t start)
{
    return (int64_t)velo_zlib_adler32((uint32_t)start,
                                      (const unsigned char *)cgstr_bytes(data),
                                      cgstr_len(data));
}

struct velo_cgstr *
velo_zliblang_raw_text(velo_arena_t *velo__arena, struct velo_cgstr *data)
{
    velo_cgstr view = {cgstr_bytes(data), (int64_t)cgstr_len(data)};
    return velo_cgstr_dup(velo__arena, &view);
}
