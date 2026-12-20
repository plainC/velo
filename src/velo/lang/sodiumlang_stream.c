/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumlang_stream.c
 * @brief The `sodium` module's secretstream rows (velo/lang/sodiumlang.h;
 *        docs/sodium-design.md 5.9): XChaCha20-Poly1305 chunked encryption
 *        whose state lives in the stream's SENSITIVE `Array[U8]`.
 *
 * The array holds a small header, then libsodium's state. The init rows mark
 * it MOVE-ONLY (velo_cgarray_mark_move_only, velo_lang_array_mark_move_only):
 * any copy of it (a deep copy, a spawn argument or result, a channel send,
 * a parallel-for capture)
 * takes the stream and zeroes the source, so two copies can never encrypt
 * under the same nonces, and every row refuses the zeroed source
 * (VELO_SODIUMLANG_MOVED). A row never runs libsodium on the array in
 * place: it copies the state out, works on the copy, writes it back only on
 * success and zeroes the copy.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/cgarray.h" /* velo_cgarray */
#include "velo/lang/cgobj.h"   /* velo_cgstr, velo_cgalloc */
#include "velo/lang/sodiumlang.h"
#include "velo/secure_zero.h"
#include "velo/sodiumcore.h"

/* libsodium's configuration, then its prefix header (every symbol
 * velo_sodium_*), as sodiumcore.c includes them. */
#include "velo/lib/sodium/velo_sodium_config.h"
#include "velo/lib/sodium/velo_sodium_prefix.h"
/* The separators keep clang-format from sorting libsodium's headers first. */
#include "velo/lib/sodium/include/sodium/crypto_secretstream_xchacha20poly1305.h"

/* The stream array: magic, kind, flags (8 bytes each), then libsodium's
 * state. */
enum {
    KEY_BYTES = 32,
    HEAD_MAGIC = 0,
    HEAD_KIND = 8,
    HEAD_FLAGS = 16,
    HEAD_BYTES = 24,
    SS_BYTES = (int)sizeof(crypto_secretstream_xchacha20poly1305_state),
    FLAG_FINAL = 1
};

#define STREAM_MAGIC UINT64_C(0x76656c6f53537431) /* "veloSSt1" */

_Static_assert(VELO_SODIUMLANG_STREAM_HEADER_BYTES ==
                       crypto_secretstream_xchacha20poly1305_HEADERBYTES &&
                   VELO_SODIUMLANG_STREAM_ABYTES ==
                       crypto_secretstream_xchacha20poly1305_ABYTES &&
                   KEY_BYTES == crypto_secretstream_xchacha20poly1305_KEYBYTES,
               "secretstream's sizes");
_Static_assert(HEAD_BYTES + SS_BYTES <= VELO_SODIUMLANG_STREAM_STATE_BYTES,
               "the stream array holds its header and libsodium's state");

static uint64_t
get_u64(const unsigned char *st, size_t at)
{
    uint64_t v;
    memcpy(&v, st + at, sizeof v);
    return v;
}

static void
put_u64(unsigned char *st, size_t at, uint64_t v)
{
    memcpy(st + at, &v, sizeof v);
}

/* Is @p st a set-up stream of @p kind? VELO_SODIUMLANG_OK, _MOVED (zeroed:
 * a copy took it), _FINISHED (after its FINAL chunk) or _MISUSE. */
static int64_t
stream_check(const unsigned char *st, size_t st_len, int64_t kind)
{
    if (st == NULL || st_len != VELO_SODIUMLANG_STREAM_STATE_BYTES) {
        return VELO_SODIUMLANG_MISUSE;
    }
    if (get_u64(st, HEAD_MAGIC) == 0 && get_u64(st, HEAD_KIND) == 0) {
        return VELO_SODIUMLANG_MOVED;
    }
    if (get_u64(st, HEAD_MAGIC) != STREAM_MAGIC ||
        get_u64(st, HEAD_KIND) != (uint64_t)kind) {
        return VELO_SODIUMLANG_MISUSE;
    }
    if ((get_u64(st, HEAD_FLAGS) & FLAG_FINAL) != 0) {
        return VELO_SODIUMLANG_FINISHED;
    }
    return VELO_SODIUMLANG_OK;
}

/* Write a fresh header of @p kind and libsodium's state @p ss into @p st. */
static void
stream_setup(unsigned char *st, int64_t kind,
             const crypto_secretstream_xchacha20poly1305_state *ss)
{
    memset(st, 0, VELO_SODIUMLANG_STREAM_STATE_BYTES);
    put_u64(st, HEAD_MAGIC, STREAM_MAGIC);
    put_u64(st, HEAD_KIND, (uint64_t)kind);
    memcpy(st + HEAD_BYTES, ss, SS_BYTES);
}

/* Mark @p st finished and wipe libsodium's state (its key): no row runs it
 * again. */
static void
stream_finish(unsigned char *st)
{
    put_u64(st, HEAD_FLAGS, FLAG_FINAL);
    velo_secure_zero(st + HEAD_BYTES, SS_BYTES);
}

/* An absent span reads as the empty one: libsodium is never handed NULL. */
static const unsigned char *
span_or_empty(const unsigned char *p)
{
    static const unsigned char empty[1] = {0};
    return p != NULL ? p : empty;
}

int64_t
velo_sodiumlang_stream_init_push_span(const unsigned char *k, size_t k_len,
                                      unsigned char *st, size_t st_len,
                                      unsigned char *header)
{
    if (k == NULL || k_len != KEY_BYTES || st == NULL ||
        st_len != VELO_SODIUMLANG_STREAM_STATE_BYTES ||
        velo_sodium_core_init() != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    crypto_secretstream_xchacha20poly1305_state ss;
    crypto_secretstream_xchacha20poly1305_init_push(&ss, header, k);
    stream_setup(st, VELO_SODIUMLANG_STREAM_PUSH, &ss);
    velo_secure_zero(&ss, sizeof ss);
    return VELO_SODIUMLANG_OK;
}

int64_t
velo_sodiumlang_stream_init_pull_span(const unsigned char *k, size_t k_len,
                                      unsigned char *st, size_t st_len,
                                      const unsigned char *header,
                                      size_t header_len)
{
    if (k == NULL || k_len != KEY_BYTES || st == NULL ||
        st_len != VELO_SODIUMLANG_STREAM_STATE_BYTES ||
        velo_sodium_core_init() != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    if (header == NULL || header_len != VELO_SODIUMLANG_STREAM_HEADER_BYTES) {
        return VELO_SODIUMLANG_TOO_SHORT;
    }
    crypto_secretstream_xchacha20poly1305_state ss;
    if (crypto_secretstream_xchacha20poly1305_init_pull(&ss, header, k) != 0) {
        velo_secure_zero(&ss, sizeof ss);
        return VELO_SODIUMLANG_MISUSE;
    }
    stream_setup(st, VELO_SODIUMLANG_STREAM_PULL, &ss);
    velo_secure_zero(&ss, sizeof ss);
    return VELO_SODIUMLANG_OK;
}

int64_t
velo_sodiumlang_stream_push_span(unsigned char *st, size_t st_len,
                                 const unsigned char *m, size_t m_len,
                                 const unsigned char *ad, size_t ad_len,
                                 int64_t tag, unsigned char *out)
{
    int64_t rc = stream_check(st, st_len, VELO_SODIUMLANG_STREAM_PUSH);
    if (rc != VELO_SODIUMLANG_OK) {
        return rc;
    }
    unsigned char t;
    switch (tag) {
    case VELO_SODIUMLANG_TAG_MESSAGE:
        t = crypto_secretstream_xchacha20poly1305_TAG_MESSAGE;
        break;
    case VELO_SODIUMLANG_TAG_REKEY:
        t = crypto_secretstream_xchacha20poly1305_TAG_REKEY;
        break;
    case VELO_SODIUMLANG_TAG_FINAL:
        t = crypto_secretstream_xchacha20poly1305_TAG_FINAL;
        break;
    default:
        return VELO_SODIUMLANG_MISUSE;
    }
    if (m_len > crypto_secretstream_xchacha20poly1305_messagebytes_max()) {
        return VELO_SODIUMLANG_MISUSE;
    }
    crypto_secretstream_xchacha20poly1305_state ss;
    memcpy(&ss, st + HEAD_BYTES, SS_BYTES);
    int r = crypto_secretstream_xchacha20poly1305_push(
        &ss, out, NULL, span_or_empty(m), m_len, ad, ad_len, t);
    if (r == 0) {
        memcpy(st + HEAD_BYTES, &ss, SS_BYTES);
        if (tag == VELO_SODIUMLANG_TAG_FINAL) {
            stream_finish(st);
        }
    }
    velo_secure_zero(&ss, sizeof ss);
    return r == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_MISUSE;
}

int64_t
velo_sodiumlang_stream_pull_span(unsigned char *st, size_t st_len,
                                 const unsigned char *c, size_t c_len,
                                 const unsigned char *ad, size_t ad_len,
                                 unsigned char *out, int64_t *final)
{
    *final = 0;
    int64_t rc = stream_check(st, st_len, VELO_SODIUMLANG_STREAM_PULL);
    if (rc != VELO_SODIUMLANG_OK) {
        return rc;
    }
    if (c_len < VELO_SODIUMLANG_STREAM_ABYTES) {
        return VELO_SODIUMLANG_TOO_SHORT;
    }
    if (c_len - VELO_SODIUMLANG_STREAM_ABYTES >
        crypto_secretstream_xchacha20poly1305_messagebytes_max()) {
        return VELO_SODIUMLANG_FORGED; /* no stream makes one this long */
    }
    crypto_secretstream_xchacha20poly1305_state ss;
    memcpy(&ss, st + HEAD_BYTES, SS_BYTES);
    unsigned char t = 0;
    int r = crypto_secretstream_xchacha20poly1305_pull(
        &ss, out, NULL, &t, span_or_empty(c), c_len, ad, ad_len);
    if (r == 0) {
        memcpy(st + HEAD_BYTES, &ss, SS_BYTES);
        if (t == crypto_secretstream_xchacha20poly1305_TAG_FINAL) {
            stream_finish(st);
            *final = 1;
        }
    }
    velo_secure_zero(&ss, sizeof ss);
    return r == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_FORGED;
}

/* An array's bytes, or NULL (with @p *len 0) when it is not one span. */
static unsigned char *
array_span(struct velo_cgarray *a, size_t *len)
{
    *len = 0;
    if (a == NULL || a->velo__data == NULL || a->velo__ndim != 1 ||
        a->velo__strides[0] != 1 || a->velo__count <= 0) {
        return NULL;
    }
    *len = (size_t)a->velo__count;
    return a->velo__data + a->velo__off;
}

/* The emitted C's side: a str's bytes and length. */
static const unsigned char *
str_span(const struct velo_cgstr *s, size_t *len)
{
    if (s == NULL || s->velo__bytes == NULL || s->velo__len <= 0) {
        *len = 0;
        return NULL;
    }
    *len = (size_t)s->velo__len;
    return (const unsigned char *)s->velo__bytes;
}

/* Write @p v to element @p i of an I64 status array (a misused one, or one
 * too short, is left). */
static void
put_at(struct velo_cgarray *st, int64_t i, int64_t v)
{
    if (st != NULL && st->velo__data != NULL && st->velo__ndim == 1 &&
        st->velo__strides[0] == 1 && st->velo__count > i) {
        memcpy(st->velo__data + (size_t)(st->velo__off + i) * sizeof v, &v,
               sizeof v);
    }
}

/* A str of @p len bytes in @p arena whose bytes the caller fills; NULL (the
 * fault latched) when it cannot be made. */
static struct velo_cgstr *
str_of_len(velo_arena_t *arena, size_t len, unsigned char **bytes)
{
    unsigned char *buf = velo_cgalloc(arena, len + 1);
    velo_cgstr *s = buf != NULL ? velo_cgalloc(arena, sizeof *s) : NULL;
    if (s == NULL) {
        return NULL;
    }
    buf[len] = '\0';
    s->velo__bytes = (const char *)buf;
    s->velo__len = (int64_t)len;
    *bytes = buf;
    return s;
}

struct velo_cgstr *
velo_sodiumlang_stream_init_push(velo_arena_t *velo__arena,
                                 struct velo_cgarray *k,
                                 struct velo_cgarray *st)
{
    size_t k_len;
    size_t st_len;
    const unsigned char *kp = array_span(k, &k_len);
    unsigned char *sp = array_span(st, &st_len);
    unsigned char header[VELO_SODIUMLANG_STREAM_HEADER_BYTES];
    if (velo_sodiumlang_stream_init_push_span(kp, k_len, sp, st_len, header) !=
        VELO_SODIUMLANG_OK) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    velo_cgarray_mark_move_only(st);
    velo_cgstr view = {(const char *)header, sizeof header};
    return velo_cgstr_dup(velo__arena, &view);
}

int64_t
velo_sodiumlang_stream_init_pull(struct velo_cgarray *k,
                                 struct velo_cgarray *st,
                                 struct velo_cgstr *header)
{
    size_t k_len;
    size_t st_len;
    size_t h_len;
    const unsigned char *kp = array_span(k, &k_len);
    unsigned char *sp = array_span(st, &st_len);
    const unsigned char *hp = str_span(header, &h_len);
    int64_t rc =
        velo_sodiumlang_stream_init_pull_span(kp, k_len, sp, st_len, hp, h_len);
    if (rc == VELO_SODIUMLANG_OK) {
        velo_cgarray_mark_move_only(st);
    }
    return rc;
}

struct velo_cgstr *
velo_sodiumlang_stream_push(velo_arena_t *velo__arena, struct velo_cgarray *st,
                            struct velo_cgstr *m, struct velo_cgstr *ad,
                            int64_t tag, struct velo_cgarray *rc)
{
    size_t st_len;
    size_t m_len;
    size_t ad_len;
    unsigned char *sp = array_span(st, &st_len);
    const unsigned char *mp = str_span(m, &m_len);
    const unsigned char *ap = str_span(ad, &ad_len);
    int64_t r = stream_check(sp, st_len, VELO_SODIUMLANG_STREAM_PUSH);
    if (r != VELO_SODIUMLANG_OK) {
        put_at(rc, 0, r);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    unsigned char *out;
    struct velo_cgstr *s =
        str_of_len(velo__arena, m_len + VELO_SODIUMLANG_STREAM_ABYTES, &out);
    if (s == NULL) {
        return &velo_cg_oom_str; /* velo_cgalloc latched the fault */
    }
    r = velo_sodiumlang_stream_push_span(sp, st_len, mp, m_len, ap, ad_len, tag,
                                         out);
    put_at(rc, 0, r);
    if (r != VELO_SODIUMLANG_OK) {
        s->velo__len = 0;
    }
    return s;
}

struct velo_cgstr *
velo_sodiumlang_stream_pull(velo_arena_t *velo__arena, struct velo_cgarray *st,
                            struct velo_cgstr *c, struct velo_cgstr *ad,
                            struct velo_cgarray *rc)
{
    size_t st_len;
    size_t c_len;
    size_t ad_len;
    unsigned char *sp = array_span(st, &st_len);
    const unsigned char *cp = str_span(c, &c_len);
    const unsigned char *ap = str_span(ad, &ad_len);
    int64_t r = stream_check(sp, st_len, VELO_SODIUMLANG_STREAM_PULL);
    if (r == VELO_SODIUMLANG_OK && c_len < VELO_SODIUMLANG_STREAM_ABYTES) {
        r = VELO_SODIUMLANG_TOO_SHORT;
    }
    if (r != VELO_SODIUMLANG_OK) {
        put_at(rc, 0, r);
        put_at(rc, 1, 0);
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    unsigned char *out;
    struct velo_cgstr *s =
        str_of_len(velo__arena, c_len - VELO_SODIUMLANG_STREAM_ABYTES, &out);
    if (s == NULL) {
        return &velo_cg_oom_str; /* velo_cgalloc latched the fault */
    }
    int64_t final = 0;
    r = velo_sodiumlang_stream_pull_span(sp, st_len, cp, c_len, ap, ad_len, out,
                                         &final);
    put_at(rc, 0, r);
    put_at(rc, 1, final);
    if (r != VELO_SODIUMLANG_OK) {
        s->velo__len = 0;
    }
    return s;
}
