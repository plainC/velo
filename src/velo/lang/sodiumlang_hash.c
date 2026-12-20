/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumlang_hash.c
 * @brief The `sodium` module's `generichash` rows (velo/lang/sodiumlang.h;
 *        docs/sodium-design.md section 6, DEC-SODIUM-17): BLAKE2b keyed by
 *        a `SecretKey`'s SENSITIVE array, over hashlib's span forms, so the
 *        key never becomes an ordinary `bytes` value.
 */
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"
#include "velo/lang/cgarray.h" /* velo_cgarray */
#include "velo/lang/cgobj.h"   /* velo_cgstr, velo_cgstr_dup */
#include "velo/lang/hashliblang.h"
#include "velo/lang/sodiumlang.h"

int64_t
velo_sodiumlang_gh_init_span(const unsigned char *k, size_t k_len,
                             int64_t keyed, unsigned char *st, size_t st_len,
                             int64_t size)
{
    if (keyed != 0 && (k == NULL || k_len == 0)) {
        return VELO_SODIUMLANG_MISUSE;
    }
    return velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, st_len,
                                      size, keyed != 0 ? k : NULL,
                                      keyed != 0 ? k_len : 0, NULL, 0, NULL,
                                      0) == 0
               ? VELO_SODIUMLANG_OK
               : VELO_SODIUMLANG_MISUSE;
}

int64_t
velo_sodiumlang_gh_update_span(unsigned char *st, size_t st_len,
                               const unsigned char *m, size_t m_len)
{
    return velo_hashliblang_update_span(VELO_HASHLIBLANG_BLAKE2B, st, st_len, m,
                                        m_len) == 0
               ? VELO_SODIUMLANG_OK
               : VELO_SODIUMLANG_MISUSE;
}

int64_t
velo_sodiumlang_gh_digest_span(const unsigned char *st, size_t st_len,
                               int64_t size, unsigned char *out)
{
    return velo_hashliblang_digest_span(VELO_HASHLIBLANG_BLAKE2B, st, st_len,
                                        size, out);
}

/* An array's one span of bytes, or NULL (sodiumlang.c's key rule). */
static unsigned char *
array_span(struct velo_cgarray *a, size_t *len)
{
    *len = 0;
    if (a == NULL || a->velo__data == NULL || a->velo__ndim != 1 ||
        a->velo__strides[0] != 1) {
        return NULL;
    }
    *len = (size_t)a->velo__count;
    return a->velo__data + a->velo__off;
}

int64_t
velo_sodiumlang_gh_init(struct velo_cgarray *k, int64_t keyed,
                        struct velo_cgarray *st, int64_t size)
{
    size_t k_len;
    size_t st_len;
    const unsigned char *kp = array_span(k, &k_len);
    unsigned char *sp = array_span(st, &st_len);
    return velo_sodiumlang_gh_init_span(kp, k_len, keyed, sp, st_len, size);
}

int64_t
velo_sodiumlang_gh_update(struct velo_cgarray *st, struct velo_cgstr *m)
{
    size_t st_len;
    unsigned char *sp = array_span(st, &st_len);
    const unsigned char *mp =
        m != NULL ? (const unsigned char *)m->velo__bytes : NULL;
    size_t m_len = m != NULL && m->velo__len > 0 ? (size_t)m->velo__len : 0;
    return velo_sodiumlang_gh_update_span(sp, st_len, mp, m_len);
}

struct velo_cgstr *
velo_sodiumlang_gh_digest(velo_arena_t *velo__arena, struct velo_cgarray *st,
                          int64_t size)
{
    size_t st_len;
    unsigned char out[VELO_HASHLIBLANG_MAX_DIGEST];
    const unsigned char *sp = array_span(st, &st_len);
    int64_t len = velo_sodiumlang_gh_digest_span(sp, st_len, size, out);
    velo_cgstr view = {(const char *)out, len > 0 ? len : 0};
    return velo_cgstr_dup(velo__arena, &view);
}
